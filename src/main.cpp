#include "engine.h"
#include "resource.h"
#include "shaders.h"
#include "ui.h"
#include "widgets.h"
#include <shellapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <random>

namespace {
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT_PTR kSlowTimer = 1;
enum Command { kNext = 1, kPause, kSettings, kTasks, kExit };

double seconds() {
    static const double frequency = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (double)f.QuadPart; }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart / frequency;
}

class App {
public:
    explicit App(HINSTANCE instance) : instance_(instance) {}
    int run();

private:
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    void rebuild();
    void reload();
    void slowTick();
    void updatePaused();
    void nextWallpaper(bool random);
    void addTrayIcon();
    void showMenu();
    void command(int id);

    HINSTANCE instance_;
    HWND window_ = nullptr;
    UINT taskbarCreated_ = 0;
    Config config_;
    Gpu gpu_;
    DesktopHost host_;
    std::vector<std::unique_ptr<Surface>> surfaces_;
    std::unique_ptr<Panel> panel_;
    StatsSampler sampler_;
    bool userPaused_ = false, locked_ = false, displayOff_ = false, onBattery_ = false, allCovered_ = false, restart_ = false;
    ULONGLONG lastShuffle_ = GetTickCount64();
    std::mt19937 random_{std::random_device{}()};
};

LRESULT CALLBACK App::proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto* app = (App*)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (app) app->window_ = window;
    return app ? app->handle(message, w, l) : DefWindowProcW(window, message, w, l);
}

void App::rebuild() {
    surfaces_.clear();
    panel_.reset();
    if (gpu_.lost() && !gpu_.create()) return;
    host_ = findDesktopHost();
    for (const auto& monitor : listMonitors()) {
        auto surface = std::make_unique<Surface>(gpu_, monitor, host_, instance_);
        if (!surface->play(config_.forMonitor(monitor.device), config_)) surface->play(kFallback, config_);
        surfaces_.push_back(std::move(surface));
    }
    updatePaused();
    slowTick();
}

void App::reload() {
    config_.load();
    // Graphics drivers keep tens of MB of video code loaded for the life of the process, so start a fresh one.
    if (gpu_.videoManager && std::ranges::none_of(surfaces_, [this](auto& s) { return kindOf(config_.forMonitor(s->monitor().device)) == SourceKind::Video; })) {
        restart_ = true;
        DestroyWindow(window_);
        return;
    }
    for (auto& surface : surfaces_) {
        const auto& source = config_.forMonitor(surface->monitor().device);
        if (surface->source() == source) surface->applySettings(config_);
        else if (!surface->play(source, config_)) surface->play(kFallback, config_);
    }
    updatePaused();
    slowTick();
}

void App::updatePaused() {
    std::vector<MonitorInfo> monitors;
    for (auto& surface : surfaces_) monitors.push_back(surface->monitor());
    auto covered = config_.pauseWhenCovered ? coveredMonitors(monitors) : std::vector<bool>(monitors.size());
    const bool everything = userPaused_ || locked_ || displayOff_ || (onBattery_ && config_.battery == BatteryMode::Pause);
    for (size_t i = 0; i < surfaces_.size(); i++) surfaces_[i]->setPaused(everything || covered[i]);
    allCovered_ = std::ranges::all_of(covered, [](bool c) { return c; });
}

void App::slowTick() {
    SYSTEM_POWER_STATUS power;
    onBattery_ = GetSystemPowerStatus(&power) && power.ACLineStatus == 0;
    updatePaused();
    if (locked_ || displayOff_) return;

    static const Stats none;
    const Stats& stats = config_.stats || config_.taskbarStats ? sampler_.sample() : none;
    const bool wantsDesktop = config_.clock || config_.stats;
    if (!wantsDesktop && !config_.taskbarStats) panel_.reset();
    else if (!panel_) panel_ = std::make_unique<Panel>(instance_);

    Surface* primary = nullptr;
    for (auto& surface : surfaces_) if (!primary || (!surface->monitor().rect.left && !surface->monitor().rect.top)) primary = surface.get();
    if (primary && !wantsDesktop) primary->setOverlay(nullptr);
    if (Overlay overlay; primary && wantsDesktop && !allCovered_ && panel_->desktop(primary->monitor(), config_, stats, overlay)) primary->setOverlay(&overlay);
    if (panel_ && config_.taskbarStats) panel_->showTaskbar(stats);
    else if (panel_) panel_->hideTaskbar();
    if (config_.shuffleMinutes && !userPaused_ && GetTickCount64() - lastShuffle_ >= config_.shuffleMinutes * 60000ull) nextWallpaper(true);
}

void App::nextWallpaper(bool random) {
    lastShuffle_ = GetTickCount64();
    std::vector<std::wstring> all;
    for (const auto& s : kShaders) all.push_back(std::wstring(L"shader:") + s.id);
    for (const auto& path : config_.library) if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) all.push_back(path);
    size_t index = std::ranges::find(all, config_.wallpaper) - all.begin();
    index = random ? index + 1 + random_() % (all.size() - 1) : index + 1;
    config_.wallpaper = all[index % all.size()];
    config_.perMonitor.clear();
    config_.save();
    reload();
}

void App::addTrayIcon() {
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = window_;
    icon.uID = 1;
    icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon.uCallbackMessage = kTrayMessage;
    icon.hIcon = (HICON)LoadImageW(instance_, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    wcscpy_s(icon.szTip, kAppName);
    Shell_NotifyIconW(NIM_ADD, &icon);
}

void App::showMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kNext, L"Next wallpaper\tCtrl+Alt+Right");
    AppendMenuW(menu, MF_STRING | (userPaused_ ? MF_CHECKED : 0), kPause, L"Pause\tCtrl+Alt+P");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kSettings, L"Wallpapers and settings...");
    AppendMenuW(menu, MF_STRING, kTasks, L"Task manager...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kExit, L"Exit");
    SetMenuDefaultItem(menu, kSettings, FALSE);
    POINT at;
    GetCursorPos(&at);
    SetForegroundWindow(window_);
    command(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, window_, nullptr));
    DestroyMenu(menu);
}

void App::command(int id) {
    if (id == kNext) nextWallpaper(false);
    if (id == kPause) { userPaused_ = !userPaused_; updatePaused(); }
    if (id == kSettings) launchSelf(L"--settings");
    if (id == kTasks) launchSelf(L"--tasks");
    if (id == kExit) DestroyWindow(window_);
}

LRESULT App::handle(UINT message, WPARAM w, LPARAM l) {
    if (message == taskbarCreated_ && taskbarCreated_) {
        addTrayIcon();
        rebuild();
        return 0;
    }
    switch (message) {
    case WM_TIMER: slowTick(); return 0;
    case WM_DISPLAYCHANGE: rebuild(); return 0;
    case WM_SETTINGCHANGE: if (w == SPI_SETWORKAREA) rebuild(); return 0;
    case WM_HOTKEY: command((int)w); return 0;
    case kTrayMessage:
        if (LOWORD(l) == WM_RBUTTONUP) showMenu();
        if (LOWORD(l) == WM_LBUTTONDBLCLK) command(kSettings);
        return 0;
    case kReloadMessage: reload(); return 0;
    case WM_WTSSESSION_CHANGE:
        if (w == WTS_SESSION_LOCK) locked_ = true;
        if (w == WTS_SESSION_UNLOCK) locked_ = false;
        updatePaused();
        return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_POWERSETTINGCHANGE) {
            displayOff_ = ((POWERBROADCAST_SETTING*)l)->Data[0] == 0;
            updatePaused();
        }
        return TRUE;
    case WM_CLOSE: DestroyWindow(window_); return 0;
    case WM_DESTROY: {
        NOTIFYICONDATAW icon{};
        icon.cbSize = sizeof(icon);
        icon.hWnd = window_;
        icon.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &icon);
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(window_, message, w, l);
}

int App::run() {
    config_.load();
    if (!gpu_.create()) {
        MessageBoxW(nullptr, L"Wispdesk needs a Direct3D 11 capable graphics driver.", kAppName, MB_ICONERROR);
        return 1;
    }
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = instance_;
    c.lpszClassName = kRuntimeClass;
    RegisterClassW(&c);
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    CreateWindowExW(0, kRuntimeClass, kAppName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance_, this);
    addTrayIcon();
    RegisterHotKey(window_, kNext, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_RIGHT);
    RegisterHotKey(window_, kPause, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'P');
    WTSRegisterSessionNotification(window_, NOTIFY_FOR_THIS_SESSION);
    HPOWERNOTIFY display = RegisterPowerSettingNotification(window_, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE);
    rebuild();
    SetTimer(window_, kSlowTimer, 1000, nullptr);

    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    MSG message{};
    while (message.message != WM_QUIT) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) && message.message != WM_QUIT) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (message.message == WM_QUIT) break;
        if (gpu_.lost()) rebuild();
        const int fps = onBattery_ && config_.battery == BatteryMode::Reduce ? std::max(5, config_.fps / 2) : config_.fps;
        DWORD wait = INFINITE;
        for (auto& surface : surfaces_) wait = std::min(wait, surface->tick(seconds(), fps));
        if (wait == INFINITE) {
            MsgWaitForMultipleObjectsEx(0, nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        } else {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)wait * 10000;
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            MsgWaitForMultipleObjectsEx(1, &timer, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    }
    CloseHandle(timer);
    UnregisterPowerSettingNotification(display);
    surfaces_.clear();
    panel_.reset();
    if (restart_) launchSelf(L"--background");
    else restoreStaticWallpaper();
    return 0;
}
}

void launchSelf(const wchar_t* arguments) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    ShellExecuteW(nullptr, nullptr, exe, arguments, nullptr, SW_SHOWNORMAL);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR arguments, int) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const std::wstring_view args = arguments;
    HWND running = FindWindowW(kRuntimeClass, nullptr);
    if (args.contains(L"--settings")) return showSettings(instance);
    if (args.contains(L"--tasks")) return showTasks(instance);
    if (args.contains(L"--exit")) {
        if (running) PostMessageW(running, WM_CLOSE, 0, 0);
        return 0;
    }
    if (running) {
        if (!args.contains(L"--background")) launchSelf(L"--settings");
        return 0;
    }
    return App(instance).run();
}

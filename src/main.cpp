#include "app.h"
#include "audio.h"
#include "clock.h"
#include "dock.h"
#include "icons.h"
#include "menubar.h"
#include "pictures.h"
#include "radio.h"
#include "resource.h"
#include "ui.h"
#include <shellapi.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <wtsapi32.h>

namespace {
constexpr UINT kTrayMessage = WM_APP + 1, kKeyMessage = WM_APP + 4;
constexpr UINT_PTR kSecond = 1, kPointer = 2, kSoon = 3, kScreens = 4, kWake = 5;
enum Command { kNext = 1, kSettings, kTasks, kApps, kExit, kSnapFirst = 100 };

// Version 1 has a different window, and Windows may reopen it at any time after signing in. Its wallpaper would cover this one's.
void closeVersion1() {
    if (HWND old = FindWindowW(L"WispdeskRuntime", kAppName)) PostMessageW(old, WM_CLOSE, 0, 0);
}

class App {
public:
    explicit App(HINSTANCE instance) : instance_(instance) {}
    int run();

private:
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    void apply();
    void tick();
    void addTrayIcon();
    void showMenu();
    void command(int id);
    void registerKeys();
    void guardTaskbar();
    void repaintScene();
    void specialKey(DWORD key);
    static LRESULT CALLBACK keyboard(int code, WPARAM w, LPARAM l);

    HINSTANCE instance_;
    HWND window_ = nullptr;
    UINT taskbarCreated_ = 0;
    Config config_;
    StatsSampler sampler_;
    struct Desk {
        std::unique_ptr<MenuBar> bar;
        std::unique_ptr<DeskClock> clock;
    };
    std::vector<Screen> screens_;
    std::vector<Desk> desks_;  // one for each of them
    std::unique_ptr<Dock> dock_;
    void rebuild();
    void wake();
    HHOOK hook_ = nullptr;
    HWINEVENTHOOK shown_ = nullptr, switched_ = nullptr, minimised_ = nullptr;
    static inline bool hiding_ = false;
    void watchWindows();
    bool guarded_ = false;
    int paintedAt_ = -1;
    ULONGLONG peekedAt_ = 0;
    static inline HWND target_ = nullptr;
    static inline bool ownVolume_ = false;
    ULONGLONG lastShuffle_ = GetTickCount64(), startedAt_ = lastShuffle_, tickedAt_ = 0;
    bool trimmed_ = false;
};

LRESULT CALLBACK App::proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto* app = (App*)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (app) app->window_ = window;
    return app ? app->handle(message, w, l) : DefWindowProcW(window, message, w, l);
}

void App::apply() {
    config_.load();
    currentLook(true);
    const bool hide = config_.hideTaskbar && config_.showDock;
    if (hide) guardTaskbar();
    setTaskbarHidden(hide);
    hiding_ = hide;
    watchWindows();
    if (screens_.empty()) screens_ = screens();
    desks_.resize(screens_.size());
    for (size_t i = 0; i < desks_.size(); i++) {
        auto& desk = desks_[i];
        if (!config_.menuBar) desk.bar.reset();
        else if (!desk.bar) desk.bar = std::make_unique<MenuBar>(instance_, screens_[i]);
        if (!config_.clock) desk.clock.reset();
        else if (!desk.clock) desk.clock = std::make_unique<DeskClock>(instance_, screens_[i].area);
    }
    if (!config_.showDock) dock_.reset();
    else if (!dock_) dock_ = std::make_unique<Dock>(instance_, config_, screens_);
    registerKeys();
    tick();
    for (auto& desk : desks_) {
        if (desk.bar) desk.bar->redraw();
        if (desk.clock) desk.clock->refresh(config_.clockStyle, true);
    }
    if (dock_) dock_->redraw();
}

// Starts over after a monitor was added, removed or changed, or Explorer restarted.
void App::rebuild() {
    screens_ = screens();
    desks_.clear();
    dock_.reset();
    apply();
}

// After sleep or unlocking, Windows may have dropped the keyboard hook and brought its taskbar back.
void App::wake() {
    if (hook_) UnhookWindowsHookEx(hook_);
    hook_ = nullptr;
    MenuBar::forgetConnections();
    const auto now = screens();
    if (std::ranges::equal(now, screens_, [](auto& a, auto& b) { return a.samePlace(b); })) apply();
    else rebuild();
}

// Windows reports these events as they happen, which is both quicker and cheaper than looking for them.
void App::watchWindows() {
    if (shown_) UnhookWinEvent(shown_);
    shown_ = nullptr;
    target_ = window_;
    DWORD process = 0;
    const DWORD thread = GetWindowThreadProcessId(FindWindowW(L"Shell_TrayWnd", nullptr), &process);
    // Explorer brings its hidden taskbar back when the pointer touches the edge of the screen. Send it straight away again.
    if (hiding_ && thread) shown_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, [](HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD) {
        wchar_t name[32] = L"";
        if (object != OBJID_WINDOW || !hiding_ || taskbarPeeking) return;
        GetClassNameW(window, name, 32);
        if (!wcscmp(name, L"Shell_TrayWnd") || !wcscmp(name, L"Shell_SecondaryTrayWnd")) ShowWindow(window, SW_HIDE);
    }, process, thread, WINEVENT_OUTOFCONTEXT);
    const WINEVENTPROC changed = [](HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) { PostMessageW(target_, kWindowsMessage, 0, 0); };
    if (!switched_) switched_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, changed, 0, 0, WINEVENT_OUTOFCONTEXT);
    if (!minimised_) minimised_ = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, changed, 0, 0, WINEVENT_OUTOFCONTEXT);
}

// A tiny helper process that only waits for this one to end, so the Windows taskbar returns even after a crash.
void App::guardTaskbar() {
    if (guarded_) return;
    guarded_ = true;
    launchSelf(L"--guard " + std::to_wstring(GetCurrentProcessId()));
}

// Scenes follow the sun: repaint now and then, but never while nobody can see it.
void App::repaintScene() {
    SYSTEMTIME now;
    GetLocalTime(&now);
    const int slot = (now.wHour * 60 + now.wMinute) / 10;
    if (paintedAt_ < 0) paintedAt_ = slot;
    if (slot == paintedAt_ || std::ranges::all_of(screens_, &Screen::covered) || !config_.followTime || !config_.picture.starts_with(L"scene:")) return;
    paintedAt_ = slot;
    launchSelf(L"--use " + config_.picture);
}

LRESULT CALLBACK App::keyboard(int code, WPARAM w, LPARAM l) {
    // Only the Windows key on its own and the volume keys are looked at. Nothing is recorded or stored.
    static bool held = false, alone = false;
    static DWORD lastDown = 0;
    const auto& k = *(KBDLLHOOKSTRUCT*)l;
    if (code == HC_ACTION && k.vkCode != 0xE8) {
        const bool down = w == WM_KEYDOWN || w == WM_SYSKEYDOWN;
        if (k.vkCode == VK_LWIN || k.vkCode == VK_RWIN) {
            // Locking the PC hides the key's release, so a press after a pause always counts as a new one.
            const bool fresh = !held || k.time - lastDown > 1500;
            if (down) lastDown = k.time;
            if (down && fresh) {
                held = alone = true;
                // Any other key in the same press stops Windows from opening the Start menu; this unused code does nothing else.
                PostMessageW(target_, kKeyMessage, 0xE8, 0);
            } else if (!down) {
                if (alone) PostMessageW(target_, kKeyMessage, VK_LWIN, 0);
                held = alone = false;
            }
        } else {
            if (down) alone = false;
            if (ownVolume_ && (k.vkCode == VK_VOLUME_UP || k.vkCode == VK_VOLUME_DOWN || k.vkCode == VK_VOLUME_MUTE)) {
                if (down) PostMessageW(target_, kKeyMessage, k.vkCode, 0);
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}

void App::specialKey(DWORD key) {
    if (key == 0xE8) {
        INPUT keys[2]{};
        for (auto& i : keys) { i.type = INPUT_KEYBOARD; i.ki.wVk = 0xE8; }
        keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, keys, sizeof(INPUT));
        return;
    }
    if (key == VK_LWIN) return launchSelf(L"--apps");
    Volume volume = readVolume();
    if (volume.level < 0) return;
    if (key == VK_VOLUME_MUTE) toggleMute();
    else writeVolume(std::clamp(volume.level + (key == VK_VOLUME_UP ? 2 : -2), 0, 100));
    volume = readVolume();
    if (!desks_.empty() && desks_[0].bar) desks_[0].bar->showLevel(volume.muted || !volume.level ? 0xE74F : 0xE767, volume.muted ? 0 : volume.level);
}

void App::tick() {
    tickedAt_ = GetTickCount64();
    closeVersion1();
    // What was only needed for starting up goes back to Windows.
    if (!trimmed_ && tickedAt_ - startedAt_ > 8000) trimmed_ = SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
    const auto now = screens();
    if (!std::ranges::equal(now, screens_, [](auto& a, auto& b) { return a.samePlace(b); })) SetTimer(window_, kScreens, 700, nullptr);
    else for (size_t i = 0; i < now.size(); i++) screens_[i].work = now[i].work;
    readCoverage(screens_);
    const Stats& stats = sampler_.sample();
    for (size_t i = 0; i < desks_.size(); i++) {
        auto& [bar, clock] = desks_[i];
        // Nothing to update behind a full-screen game or video
        if (bar) bar->setFullScreen(screens_[i].fullScreen);
        if (bar && !screens_[i].fullScreen) bar->refresh(stats);
        if (clock) clock->refresh(config_.clockStyle);
    }
    if (dock_) {
        if (std::ranges::any_of(screens_, [](auto& s) { return !s.fullScreen; })) dock_->refresh();
        dock_->trackPointer(screens_);
    }
    repaintScene();
    // A peek at the notification icons lasts for as long as they are in use.
    if (HWND bar = FindWindowW(L"Shell_TrayWnd", nullptr); hiding_ && IsWindowVisible(bar)) {
        RECT area;
        POINT pointer;
        GetCursorPos(&pointer);
        GetWindowRect(bar, &area);
        wchar_t front[64] = L"";
        GetClassNameW(GetForegroundWindow(), front, 64);
        const bool inUse = PtInRect(&area, pointer) || !wcscmp(front, L"Shell_TrayWnd") || !wcscmp(front, L"TopLevelWindowForOverflowXamlIsland") || !wcscmp(front, L"XamlExplorerHostIslandWindow") || !wcscmp(front, L"NotifyIconOverflowWindow");
        if (!peekedAt_ || inUse) peekedAt_ = GetTickCount64();
        if (!taskbarPeeking || GetTickCount64() - peekedAt_ > 1500) {
            setTaskbarHidden(true);
            peekedAt_ = 0;
        }
    } else peekedAt_ = 0;
    if (config_.shuffleMinutes && GetTickCount64() - lastShuffle_ >= config_.shuffleMinutes * 60000ull) {
        lastShuffle_ = GetTickCount64();
        launchSelf(L"--next");
    }
}

void App::registerKeys() {
    target_ = window_;
    ownVolume_ = config_.menuBar;
    if (config_.ownKeys && !hook_) hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard, instance_, 0);
    if (!config_.ownKeys && hook_) {
        UnhookWindowsHookEx(hook_);
        hook_ = nullptr;
    }
    const struct { int id; UINT key; } keys[] = {
        {kNext, 'N'}, {kApps, VK_SPACE}, {kSnapFirst + (int)Snap::Left, VK_LEFT}, {kSnapFirst + (int)Snap::Right, VK_RIGHT}, {kSnapFirst + (int)Snap::Top, VK_UP},
        {kSnapFirst + (int)Snap::Bottom, VK_DOWN}, {kSnapFirst + (int)Snap::Fill, VK_RETURN}, {kSnapFirst + (int)Snap::Center, 'C'}};
    for (auto& k : keys) {
        UnregisterHotKey(window_, k.id);
        if (k.id < kSnapFirst || config_.snapKeys) RegisterHotKey(window_, k.id, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, k.key);
    }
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
    AppendMenuW(menu, MF_STRING, kNext, L"Next picture\tCtrl+Alt+N");
    AppendMenuW(menu, MF_STRING, kApps, L"Apps\tCtrl+Alt+Space");
    AppendMenuW(menu, MF_STRING, kSettings, L"Settings...");
    AppendMenuW(menu, MF_STRING, kTasks, L"Activity monitor...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kExit, L"Quit Wispdesk");
    SetMenuDefaultItem(menu, kSettings, FALSE);
    POINT at;
    GetCursorPos(&at);
    SetForegroundWindow(window_);
    command(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, window_, nullptr));
    DestroyMenu(menu);
}

void App::command(int id) {
    if (id == kNext) launchSelf(L"--next");
    if (id == kSettings) launchSelf(L"--settings");
    if (id == kTasks) launchSelf(L"--tasks");
    if (id == kApps) launchSelf(L"--apps");
    if (id == kExit) DestroyWindow(window_);
    if (id >= kSnapFirst) snapWindow(GetForegroundWindow(), (Snap)(id - kSnapFirst));
}

LRESULT App::handle(UINT message, WPARAM w, LPARAM l) {
    if (message == taskbarCreated_ && taskbarCreated_) {
        // Explorer restarted: it forgot the reserved strip and shows its taskbar again.
        addTrayIcon();
        SetTimer(window_, kScreens, 50, nullptr);
        return 0;
    }
    switch (message) {
    case WM_TIMER:
        if (w == kSoon) KillTimer(window_, kSoon);
        // A moving dock comes first; everything else can wait until it rests.
        if (w == kScreens || w == kWake) {
            // An open menu still needs the bar or dock it belongs to, so the timer tries again later.
            GUITHREADINFO state{sizeof(state)};
            if (GetGUIThreadInfo(GetCurrentThreadId(), &state) && (state.flags & GUI_INMENUMODE)) return 0;
            KillTimer(window_, w);
            w == kWake ? wake() : rebuild();
            // Paint again for the new sizes. If nothing changed, the finished painting is simply used again.
            if (config_.picture.starts_with(L"scene:")) launchSelf(L"--use " + config_.picture);
            return 0;
        }
        if (w != kPointer && dock_ && dock_->animating() && GetTickCount64() - tickedAt_ < 3000) SetTimer(window_, kSoon, 200, nullptr);
        else if (w != kPointer) tick();
        else if (dock_) dock_->trackPointer(screens_);
        return 0;
    // Monitors come and go in several steps, so wait until they have settled.
    case WM_DISPLAYCHANGE: SetTimer(window_, kScreens, 700, nullptr); return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND) SetTimer(window_, kWake, 1200, nullptr);
        return TRUE;
    case WM_WTSSESSION_CHANGE:
        if (w == WTS_SESSION_UNLOCK || w == WTS_CONSOLE_CONNECT) SetTimer(window_, kWake, 600, nullptr);
        return 0;
    case WM_SETTINGCHANGE:
        if (dock_) dock_->redraw();
        break;
    case WM_HOTKEY: command((int)w); return 0;
    case kReloadMessage: apply(); return 0;
    case kRadioMessage:
        MenuBar::forgetConnections();
        tick();
        return 0;
    // Several windows often change at once; look when they have settled.
    case kWindowsMessage:
        for (auto& desk : desks_) if (desk.clock) desk.clock->place();
        SetTimer(window_, kSoon, 50, nullptr);
        return 0;
    case kKeyMessage: specialKey((DWORD)w); return 0;
    case kTrayMessage:
        if (LOWORD(l) == WM_RBUTTONUP) showMenu();
        if (LOWORD(l) == WM_LBUTTONDBLCLK) command(kSettings);
        return 0;
    case WM_CLOSE: DestroyWindow(window_); return 0;
    // Signing out or shutting down: leave everything the way Windows had it.
    // Windows may end the program as soon as this returns, so nothing can wait until later.
    case WM_ENDSESSION:
        if (w) {
            hiding_ = false;
            desks_.clear();
            dock_.reset();
            setTaskbarHidden(false);
            DestroyWindow(window_);
        }
        return 0;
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
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS*) -> LONG { setTaskbarHidden(false); return EXCEPTION_CONTINUE_SEARCH; });
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = instance_;
    c.lpszClassName = kRuntimeClass;
    RegisterClassW(&c);
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    CreateWindowExW(0, kRuntimeClass, kAppName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance_, this);
    addTrayIcon();
    WTSRegisterSessionNotification(window_, NOTIFY_FOR_THIS_SESSION);
    apply();
    if (config_.picture.empty()) launchSelf(L"--use scene:ronin");
    else if (config_.picture.starts_with(L"scene:") && config_.followTime) launchSelf(L"--use " + config_.picture);
#ifndef WISPDESK_TEST
    if (inRunKey()) launchSelf(L"--startup");
#endif
    SetTimer(window_, kSecond, 1000, nullptr);
    SetTimer(window_, kPointer, 150, nullptr);
    for (bool running = true; running;) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) { running = false; break; }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (!running) break;
        if (dock_ && dock_->animating()) {
            dock_->frame();
            DwmFlush(); // waits for the next screen refresh
        } else WaitMessage();
    }
    hiding_ = false;
    for (HWINEVENTHOOK h : {shown_, switched_, minimised_}) if (h) UnhookWinEvent(h);
    if (hook_) UnhookWindowsHookEx(hook_);
    desks_.clear();
    dock_.reset();
    setTaskbarHidden(false);
    return 0;
}

int report(const std::wstring& problem) {
    HWND settings = FindWindowW(kSettingsClass, nullptr);
    COPYDATASTRUCT data{kPictureResult, (DWORD)((problem.size() + 1) * sizeof(wchar_t)), (void*)problem.c_str()};
    if (settings) SendMessageTimeoutW(settings, WM_COPYDATA, 0, (LPARAM)&data, SMTO_ABORTIFHUNG, 2000, nullptr);
    return problem.empty() ? 0 : 1;
}
}

void launchSelf(const std::wstring& arguments) {
#ifdef WISPDESK_TEST
    // Tests note what would be started and leave the picture and the radios alone.
    if (!arguments.starts_with(L"--guard") && !arguments.starts_with(L"--icons")) {
        wchar_t log[MAX_PATH] = L"";
        GetEnvironmentVariableW(L"WISPDESK_LOG", log, MAX_PATH);
        if (FILE* file = _wfopen(log, L"a")) {
            fwprintf(file, L"%ls\n", arguments.c_str());
            fclose(file);
        }
        return;
    }
#endif
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    // Started directly, which is quicker than asking the Windows shell to do it.
    std::wstring command = L"\"" + std::wstring(exe) + L"\" " + arguments;
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &start, &process)) return;
    AllowSetForegroundWindow(process.dwProcessId);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    int count = 0;
    wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    const std::wstring mode = count > 1 ? arguments[1] : L"", value = count > 2 ? arguments[2] : L"";
    HWND running = FindWindowW(kRuntimeClass, nullptr);

    if (mode == L"--radio") {
        // Windows' radio interface wants a different threading model from the rest of the program.
        CoUninitialize();
        const bool done = count > 3 && switchRadio(value == L"wifi" ? Radio::Wifi : Radio::Bluetooth, !wcscmp(arguments[3], L"on"));
        if (running) PostMessageW(running, kRadioMessage, 0, 0);
        return done ? 0 : 1;
    }
    if (mode == L"--guard") {
        CoUninitialize();
        if (HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, wcstoul(value.c_str(), nullptr, 10))) {
            SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
            WaitForSingleObject(parent, INFINITE);
            CloseHandle(parent);
        }
        // Leave the taskbar alone if another copy of Wispdesk has already taken over.
        if (!FindWindowW(kRuntimeClass, nullptr)) setTaskbarHidden(false);
        return 0;
    }
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token;
    Gdiplus::GdiplusStartup(&token, &input, nullptr);
    if (mode == L"--icons") return saveIcons(count, arguments);
    LocalFree(arguments);
    if (mode == L"--use") return report(usePicture(value));
    if (mode == L"--startup") {
        setStartsWithWindows(true);
        return 0;
    }
    if (mode == L"--next") return report(useNextPicture());
    if (mode == L"--restore") {
        setTaskbarHidden(false);
        restoreOriginalPicture();
        return 0;
    }
    if (mode == L"--exit") {
        if (running) PostMessageW(running, WM_CLOSE, 0, 0);
        return 0;
    }
    if (mode == L"--settings") return showSettings(instance);
    if (mode == L"--tasks") return showTasks(instance);
    if (mode == L"--apps") return showApps(instance);
    if (running) {
        if (mode != L"--background") launchSelf(L"--settings");
        return 0;
    }
    return App(instance).run();
}

#include "menubar.h"
#include "audio.h"
#include "dock.h"
#include "ui.h"
#include <windowsx.h>
#include <powrprof.h>
#include <shellapi.h>
#include <cwchar>

using namespace Gdiplus;

namespace {
constexpr UINT kBarMessage = WM_APP + 20;
constexpr float kBarHeight = 38, kPanelWidth = 340, kPanelHeight = 372, kMargin = 14, kTileHeight = 60;
enum { kAbout = 1, kPreferences, kActivity, kSleep, kRestart, kShutDown, kLockNow, kQuit };

struct TileInfo { wchar_t symbol; const wchar_t* name; };
constexpr TileInfo kTiles[] = {{0xE701, L"Wi-Fi"}, {0xE702, L"Bluetooth"}, {0xE793, L"Dark mode"}, {0xF08C, L"Night light"},
                               {0xE91B, L"Next picture"}, {0xE713, L"Settings"}, {0xE9D9, L"Activity"}, {0xE72E, L"Lock"}};

// The display driver interface laptops use for their built-in screen; far lighter than going through WMI.
struct Brightness { UCHAR policy, onMains, onBattery; };
constexpr DWORD kReadBrightness = 0x230498, kWriteBrightness = 0x23049C;

int readBrightness() {
    HANDLE lcd = CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (lcd == INVALID_HANDLE_VALUE) return -1;
    Brightness value{};
    DWORD bytes;
    SYSTEM_POWER_STATUS power;
    GetSystemPowerStatus(&power);
    const BOOL ok = DeviceIoControl(lcd, kReadBrightness, nullptr, 0, &value, sizeof(value), &bytes, nullptr);
    CloseHandle(lcd);
    return ok ? (power.ACLineStatus == 1 ? value.onMains : value.onBattery) : -1;
}

void writeBrightness(int level) {
    HANDLE lcd = CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (lcd == INVALID_HANDLE_VALUE) return;
    Brightness value{3, (UCHAR)level, (UCHAR)level};
    DWORD bytes;
    DeviceIoControl(lcd, kWriteBrightness, &value, sizeof(value), nullptr, 0, &bytes, nullptr);
    CloseHandle(lcd);
}

wchar_t batterySymbol(int percent, bool charging) {
    const int step = std::clamp((percent + 5) / 10, 0, 10);
    if (charging) return step == 10 ? 0xEA93 : step == 9 ? 0xE83E : (wchar_t)(0xE85A + step);
    return step == 10 ? 0xE83F : (wchar_t)(0xE850 + step);
}

bool darkMode() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return !light;
}

// Windows has no official way to ask; the switch is one byte in its saved settings.
bool nightLight() {
    BYTE data[1024];
    DWORD size = sizeof(data);
    static const wchar_t key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current\\default$windows.data.bluelightreduction.bluelightreductionstate\\windows.data.bluelightreduction.bluelightreductionstate";
    return RegGetValueW(HKEY_CURRENT_USER, key, L"Data", RRF_RT_REG_BINARY, nullptr, data, &size) == ERROR_SUCCESS && size > 18 && data[18] == 0x15;
}

void openTerminal() {
    wchar_t home[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH);
    // Windows Terminal where it is installed, PowerShell everywhere else
    for (const wchar_t* program : {L"wt.exe", L"powershell.exe"}) {
        SHELLEXECUTEINFOW run{};
        run.cbSize = sizeof(run);
        run.fMask = SEE_MASK_FLAG_NO_UI;
        run.lpFile = program;
        run.lpDirectory = home;
        run.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&run)) return;
    }
}

// Faint full arcs underneath, bright ones for the strength.
void drawWifi(Graphics& g, const RectF& area, float size, const Wifi& wifi, const Theme& theme) {
    const Color faint(90, theme.text.GetR(), theme.text.GetG(), theme.text.GetB());
    drawSymbol(g, 0xE701, area, size, faint);
    if (wifi.connected) drawSymbol(g, wifi.signal >= 75 ? 0xE701 : wifi.signal >= 50 ? 0xE874 : wifi.signal >= 25 ? 0xE873 : 0xE872, area, size, theme.text);
}

void toggleDarkMode() {
    const DWORD light = darkMode();
    for (auto name : {L"AppsUseLightTheme", L"SystemUsesLightTheme"})
        RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", name, REG_DWORD, &light, sizeof(light));
    SendNotifyMessageW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
}

void runSystem(const wchar_t* program, const wchar_t* arguments) {
    wchar_t folder[MAX_PATH];
    GetSystemDirectoryW(folder, MAX_PATH);
    ShellExecuteW(nullptr, nullptr, (std::wstring(folder) + L"\\" + program).c_str(), arguments, nullptr, SW_HIDE);
}
}

MenuBar::MenuBar(HINSTANCE instance, const Screen& screen) : bar_(instance, L"WispdeskMenuBar", WS_EX_NOACTIVATE), panel_(instance, L"WispdeskControls"), level_(instance, L"WispdeskLevel", WS_EX_NOACTIVATE | WS_EX_TRANSPARENT), screen_(screen) {
    bar_.onMessage([this](UINT m, WPARAM w, LPARAM l, bool& h) { return handleBar(m, w, l, h); });
    panel_.onMessage([this](UINT m, WPARAM w, LPARAM l, bool& h) { return handlePanel(m, w, l, h); });
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    data.hWnd = bar_.window();
    data.uCallbackMessage = kBarMessage;
    SHAppBarMessage(ABM_NEW, &data);
    reserve();
}

MenuBar::~MenuBar() {
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    data.hWnd = bar_.window();
    SHAppBarMessage(ABM_REMOVE, &data);
}

// Registers the strip with Windows so that maximised windows stop below it.
void MenuBar::reserve() {
    scale_ = screen_.scale;
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    data.hWnd = bar_.window();
    data.uEdge = ABE_TOP;
    data.rc = {screen_.area.left, screen_.area.top, screen_.area.right, screen_.area.top + (LONG)(kBarHeight * scale_)};
#ifndef WISPDESK_TEST  // cut-up monitors would push real windows around
    SHAppBarMessage(ABM_QUERYPOS, &data);
    data.rc.bottom = data.rc.top + (LONG)(kBarHeight * scale_);
    SHAppBarMessage(ABM_SETPOS, &data);
#endif
    if (!EqualRect(&area_, &data.rc)) drawn_.clear();
    area_ = data.rc;
}

void MenuBar::setFullScreen(bool fullScreen) {
    if (fullScreen == !bar_.visible()) return;
    if (fullScreen) bar_.hide();
    else {
        drawn_.clear();
        drawBar();
    }
}

void MenuBar::refresh(const Stats& stats) {
    stats_ = stats;
    HWND front = GetForegroundWindow();
    wchar_t name[64] = L"";
    GetClassNameW(front, name, 64);
    home_ = !front || IsIconic(front) || !wcscmp(name, L"Progman") || !wcscmp(name, L"WorkerW");
    if (home_) frontWindow_ = nullptr;
    else if (front != frontWindow_ && (wcsncmp(name, L"Wispdesk", 8) || !wcscmp(name, kSettingsClass) || !wcscmp(name, L"WispdeskTasks"))) {
        frontWindow_ = front;
        front_ = itemName(programOf(front));
    } else if (!frontWindow_) home_ = true;  // one of Wispdesk's own panels over an empty desktop
    const ULONGLONG now = GetTickCount64();
    // A new connection shows at once; otherwise this only keeps the signal strength up to date.
    if (!wifiAt_ || stats.route != route_ || now - wifiAt_ >= 10000) {
        wifiAt_ = now;
        route_ = stats.route;
        wifi_ = readWifi(false);
    }
    if (!devicesAt_ || now - devicesAt_ >= 5000) {
        devicesAt_ = now;
        bluetooth_ = readBluetooth();
    }
    if (panel_.visible() && dragging_ < 0 && now - statusAt_ >= 2000) {
        readStatus();
        drawPanel();
    }
    drawBar();
}

void MenuBar::drawBar() {
    SYSTEMTIME now;
    wchar_t day[64], time[64];
    GetLocalTime(&now);
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &now, L"ddd d MMM", day, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &now, nullptr, time, 64);
    const std::wstring power = stats_.battery < 0 ? L"" : std::to_wstring(stats_.battery) + L"%";
    const std::wstring network = stats_.wired ? L"Ethernet" : wifi_.connected ? wifi_.name.empty() ? L"Wi-Fi" : wifi_.name : L"", title = home_ ? L"Terminal" : front_;
    const std::wstring down = network.empty() ? L"" : formatRate(stats_.downBytesPerSecond), up = network.empty() ? L"" : formatRate(stats_.upBytesPerSecond);
    const std::wstring devices = !bluetooth_.devices ? L"" : (bluetooth_.device.empty() ? L"Bluetooth" : bluetooth_.device) + (bluetooth_.devices > 1 ? L" +" + std::to_wstring(bluetooth_.devices - 1) : L"");
    const std::wstring content = title + (home_ ? L"~|" : L"|") + network + down + up + std::to_wstring(wifi_.signal / 25) + L"|" + devices + L"|" + day + time + power + (stats_.charging ? L"+" : L"-") + std::to_wstring((stats_.cpu + 4) / 8) + L"," + std::to_wstring(stats_.memory / 3) + (stats_.cpu >= 90 ? L"!" : L"");
    if (content == drawn_) return;
    drawn_ = content;
    const Theme theme = currentTheme();
    zones_.clear();
    bar_.paint(area_, [&](Graphics& g) {
        const float s = scale_, w = (float)(area_.right - area_.left), top = 6 * s, h = 27 * s, pad = 12 * s;
        auto pill = [&](float x, float width) { fillRound(g, {x + 0.5f, top + 0.5f, width - 1, h - 1}, h / 2, theme.bar, &theme.line); };

        // Left: the system menu, search and the app in front
        // On the empty desktop there is no app to name, so that place offers a terminal.
        const float mark = home_ ? 23 * s : 0, name = std::min(360 * s, textWidth(title, 13 * s, true)), left = 12 * s, leftWidth = 74 * s + mark + name + pad;
        pill(left, leftWidth);
        SolidBrush accent(theme.accent), hole(Color(255, theme.bar.GetR(), theme.bar.GetG(), theme.bar.GetB()));
        g.FillEllipse(&accent, left + 11 * s, top + h / 2 - 6.5f * s, 13 * s, 13 * s);
        g.FillEllipse(&hole, left + 15.2f * s, top + h / 2 - 7.5f * s, 11 * s, 11 * s);
        drawSymbol(g, 0xE721, {left + 38 * s, top, 20 * s, h}, 13 * s, theme.dim);
        if (home_) drawSymbol(g, 0xE756, {left + 66 * s, top, 20 * s, h}, 14 * s, theme.accent);
        drawText(g, title, {left + 68 * s + mark, top, name + 4 * s, h}, 13 * s, theme.text, true);
        zones_ = {{left, left + 34 * s, kSystem}, {left + 34 * s, left + 64 * s, kSearch}};
        if (home_) zones_.push_back({left + 64 * s, left + leftWidth, kTerminal});

        // Right: clock, status and load, each in its own pill
        float x = w - 12 * s;
        const std::wstring date = day;
        const float dayWidth = textWidth(date, 13 * s), timeWidth = textWidth(time, 13 * s, true), clockWidth = dayWidth + timeWidth + 9 * s + 2 * pad;
        x -= clockWidth;
        pill(x, clockWidth);
        drawText(g, date, {x + pad, top, dayWidth + 2, h}, 13 * s, theme.dim);
        drawText(g, time, {x + pad + dayWidth + 9 * s, top, timeWidth + 2, h}, 13 * s, theme.text, true);
        zones_.push_back({x, x + clockWidth, kCalendar});

        const float powerWidth = power.empty() ? 0 : textWidth(power, 12 * s) + 30 * s, statusWidth = 62 * s + powerWidth;
        x -= statusWidth + 7 * s;
        pill(x, statusWidth);
        drawSymbol(g, 0xE70E, {x + 8 * s, top, 20 * s, h}, 10 * s, theme.dim);
        zones_.push_back({x, x + 31 * s, kTray});
        zones_.push_back({x + 31 * s, x + statusWidth, kControls});
        float at = x + 33 * s;
        if (!power.empty()) {
            drawSymbol(g, batterySymbol(stats_.battery, stats_.charging), {at, top, 22 * s, h}, 15 * s, stats_.battery <= 20 && !stats_.charging ? Color(255, 255, 92, 92) : theme.text);
            drawText(g, power, {at + 25 * s, top, powerWidth, h}, 12 * s, theme.text);
            at += powerWidth;
        }
        drawSymbol(g, 0xE9E9, {at, top, 20 * s, h}, 14 * s, theme.text);

        // Connections appear only while there is one.
        auto connection = [&](const std::wstring& name, Action action, bool speed, const std::function<void(const RectF&)>& icon) {
            if (name.empty()) return;
            const float label = std::min(130 * s, textWidth(name, 12 * s)), rate = 74 * s, width = 36 * s + label + (speed ? 8 * s + 2 * rate : pad);
            x -= width + 7 * s;
            pill(x, width);
            icon({x + 9 * s, top, 20 * s, h});
            drawText(g, name, {x + 34 * s, top, label + 3 * s, h}, 12 * s, theme.text);
            // The figures keep a fixed place, so that nothing jumps about as they change.
            for (int i = 0; speed && i < 2; i++) drawText(g, (i ? L"\u2191 " + up : L"\u2193 " + down), {x + 44 * s + label + i * rate, top, rate, h}, 11 * s, theme.dim);
            zones_.push_back({x, x + width, action});
        };
        // On a narrow screen the least important things make room: first the speeds, then the load, then the names.
        auto pillWidth = [&](const std::wstring& name) { return name.empty() ? 0 : 43 * s + std::min(130 * s, textWidth(name, 12 * s)) + pad; };
        const float speeds = network.empty() ? 0 : 144 * s, loads = 139 * s;
        float spare = x - (left + leftWidth) - 14 * s - pillWidth(network) - pillWidth(devices) - loads - speeds;
        const bool showSpeed = spare >= 0;
        if (!showSpeed) spare += speeds;
        const bool showLoad = spare >= 0;
        if (!showLoad) spare += loads;
        const bool showDevices = spare >= 0;
        if (!showDevices) spare += pillWidth(devices);
        if (spare >= 0) connection(network, kNetwork, showSpeed, [&](const RectF& at) { stats_.wired ? drawSymbol(g, 0xE839, at, 14 * s, theme.text) : drawWifi(g, at, 14 * s, wifi_, theme); });
        if (showDevices) connection(devices, kDevices, false, [&](const RectF& at) { drawSymbol(g, 0xE702, at, 13 * s, theme.text); });

        if (!showLoad) return;
        const float loadWidth = 132 * s;
        x -= loadWidth + 7 * s;
        pill(x, loadWidth);
        zones_.push_back({x, x + loadWidth, kActivityMonitor});
        const struct { const wchar_t* label; int value; } meters[] = {{L"CPU", stats_.cpu}, {L"RAM", stats_.memory}};
        for (int i = 0; i < 2; i++) {
            const float mx = x + pad + i * 57 * s, size = 13 * s, my = top + (h - size) / 2;
            Pen track(Color(60, 255, 255, 255), 2.4f * s), fill(meters[i].value >= 90 ? Color(255, 255, 92, 92) : theme.accent, 2.4f * s);
            g.DrawEllipse(&track, mx, my, size, size);
            g.DrawArc(&fill, mx, my, size, size, -90, meters[i].value * 3.6f);
            drawText(g, meters[i].label, {mx + 20 * s, top, 36 * s, h}, 11 * s, theme.dim, true);
        }
    });
}

void MenuBar::showLevel(wchar_t symbol, int level) {
    const Theme theme = currentTheme();
    const float s = scale_;
    const LONG width = (LONG)(236 * s), height = (LONG)(40 * s), x = (area_.left + area_.right - width) / 2;
    level_.paint({x, area_.top + (LONG)(6 * s), x + width, area_.top + (LONG)(6 * s) + height}, [&](Graphics& g) {
        fillRound(g, {0.5f, 0.5f, width - 1.f, height - 1.f}, height / 2.f, theme.panel, &theme.line);
        drawSymbol(g, symbol, {12 * s, 0, 24 * s, (float)height}, 16 * s, theme.text);
        const RectF track(46 * s, height / 2.f - 3 * s, 138 * s, 6 * s);
        fillRound(g, track, 3 * s, Color(50, 255, 255, 255));
        if (level > 0) fillRound(g, {track.X, track.Y, std::max(6 * s, track.Width * level / 100), track.Height}, 3 * s, theme.accent);
        drawText(g, std::to_wstring(level), {188 * s, 0, 34 * s, (float)height}, 13 * s, theme.text, true, StringAlignmentFar);
    });
    level_.onMessage([this](UINT m, WPARAM, LPARAM, bool& handled) -> LRESULT {
        if (m == WM_TIMER) {
            KillTimer(level_.window(), 1);
            level_.hide();
            handled = true;
        }
        return 0;
    });
    SetTimer(level_.window(), 1, 1400, nullptr);
}

void MenuBar::systemMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kAbout, L"About this PC");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kPreferences, L"Wispdesk settings...");
    AppendMenuW(menu, MF_STRING, kActivity, L"Activity monitor...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kSleep, L"Sleep");
    AppendMenuW(menu, MF_STRING, kRestart, L"Restart...");
    AppendMenuW(menu, MF_STRING, kShutDown, L"Shut down...");
    AppendMenuW(menu, MF_STRING, kLockNow, L"Lock screen");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kQuit, L"Quit Wispdesk");
    SetForegroundWindow(bar_.window());
    const int choice = TrackPopupMenu(menu, TPM_RETURNCMD, area_.left + (int)(8 * scale_), area_.bottom, 0, bar_.window(), nullptr);
    DestroyMenu(menu);
    auto sure = [&](const wchar_t* question) { return MessageBoxW(nullptr, question, kAppName, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND) == IDYES; };
    if (choice == kAbout) openItem(L"ms-settings:about");
    if (choice == kPreferences) launchSelf(L"--settings");
    if (choice == kActivity) launchSelf(L"--tasks");
    if (choice == kSleep) SetSuspendState(FALSE, FALSE, FALSE);
    if (choice == kRestart && sure(L"Restart this PC now? Save your work first.")) runSystem(L"shutdown.exe", L"/r /t 0");
    if (choice == kShutDown && sure(L"Shut down this PC now? Save your work first.")) runSystem(L"shutdown.exe", L"/s /t 0");
    if (choice == kLockNow) LockWorkStation();
    if (choice == kQuit) PostMessageW(FindWindowW(kRuntimeClass, nullptr), WM_CLOSE, 0, 0);
}

LRESULT MenuBar::handleBar(UINT message, WPARAM w, LPARAM l, bool& handled) {
    handled = true;
    if (message == kBarMessage) {
        if (w == ABN_POSCHANGED) { reserve(); drawBar(); }
        if (w == ABN_FULLSCREENAPP) setFullScreen(l);
        return 0;
    }
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_LBUTTONUP) {
        const float x = (float)GET_X_LPARAM(l);
        for (const Zone z : std::vector(zones_)) if (x >= z.left && x < z.right) {
            if (z.action == kSystem) systemMenu();
            if (z.action == kSearch) launchSelf(L"--apps");
            if (z.action == kActivityMonitor) launchSelf(L"--tasks");
            if (z.action == kTray) peekTaskbar();
            if (z.action == kControls) toggleControls();
            if (z.action == kTerminal) openTerminal();
            if (z.action == kNetwork) openItem(L"ms-availablenetworks:");
            if (z.action == kDevices) openItem(L"ms-settings:bluetooth");
            if (z.action == kCalendar) openItem(L"ms-actioncenter:");
        }
        return 0;
    }
    handled = false;
    return 0;
}

void MenuBar::toggleControls() {
    // Clicking the button while the panel is open first deactivates the panel, which closes it.
    if (panel_.visible() || GetTickCount64() - closedAt_ < 250) { panel_.hide(); return; }
    volumeLevel_ = readVolume().level;
    brightness_ = readBrightness();
    readStatus();
    const LONG width = (LONG)(kPanelWidth * scale_), height = (LONG)(kPanelHeight * scale_), gap = (LONG)(8 * scale_);
    panelArea_ = {area_.right - gap - width, area_.bottom + gap, area_.right - gap, area_.bottom + gap + height};
    drawPanel();
    SetForegroundWindow(panel_.window());
}

RectF MenuBar::tileArea(int tile) const {
    const float width = (kPanelWidth - kMargin * 2 - 10) / 2;
    return {(kMargin + (tile % 2) * (width + 10)) * scale_, (kMargin + (tile / 2) * (kTileHeight - 6)) * scale_, width * scale_, (kTileHeight - 14) * scale_};
}

void MenuBar::readStatus() {
    statusAt_ = GetTickCount64();
    wifi_ = readWifi(true);
    internet_ = internetReachable();
    bluetooth_ = readBluetooth();
    night_ = nightLight();
    if (switching_ >= 0 && ((switching_ == kWifi ? wifi_.on : bluetooth_.on) == switchingOn_ || GetTickCount64() - switchedAt_ > 12000)) switching_ = -1;
}

// Windows takes a few seconds to switch a radio, so another process does it and the panel shows how far it is.
void MenuBar::switchTile(int tile) {
    switching_ = tile;
    switchingOn_ = tile == kWifi ? !wifi_.on : !bluetooth_.on;
    switchedAt_ = GetTickCount64();
    launchSelf(std::wstring(L"--radio ") + (tile == kWifi ? L"wifi" : L"bluetooth") + (switchingOn_ ? L" on" : L" off"));
    drawPanel();
}

std::wstring MenuBar::tileStatus(int tile, bool& on) const {
    on = false;
    if (tile == switching_) {
        on = switchingOn_;
        return switchingOn_ ? L"Turning on..." : L"Turning off...";
    }
    if (tile == kWifi) {
        on = wifi_.connected;
        if (!wifi_.present) return L"No adapter";
        if (!wifi_.on) return L"Off";
        return !wifi_.connected ? L"Not connected" : internet_ ? wifi_.name : L"No internet";
    }
    if (tile == kBluetooth) {
        on = bluetooth_.on;
        if (!bluetooth_.present) return L"No adapter";
        if (!bluetooth_.on) return L"Off";
        return !bluetooth_.devices ? L"On, no device" : bluetooth_.devices == 1 && !bluetooth_.device.empty() ? bluetooth_.device : std::to_wstring(bluetooth_.devices) + L" connected";
    }
    if (tile == kDark) return (on = darkMode()) ? L"On" : L"Off";
    if (tile == kNight) return (on = night_) ? L"On" : L"Off";
    return L"";
}

void MenuBar::drawPanel() {
    const Theme theme = currentTheme();
    panel_.paint(panelArea_, [&](Graphics& g) {
        const float s = scale_;
        fillRound(g, {0.5f, 0.5f, kPanelWidth * s - 1, kPanelHeight * s - 1}, 16 * s, theme.panel, &theme.line);
        for (int i = 0; i < kTileCount; i++) {
            const RectF tile = tileArea(i);
            bool on = false;
            const std::wstring status = tileStatus(i, on);
            const float r = 30 * s;
            fillRound(g, tile, 11 * s, theme.card);
            const RectF circle(tile.X + 8 * s, tile.Y + (tile.Height - r) / 2, r, r);
            fillRound(g, circle, r / 2, on ? theme.accent : theme.line);
            drawSymbol(g, kTiles[i].symbol, circle, 15 * s, on ? theme.panel : theme.text);
            const float textX = circle.GetRight() + 9 * s, textRoom = tile.Width - r - 22 * s;
            drawText(g, kTiles[i].name, {textX, status.empty() ? tile.Y : tile.Y + 6 * s, textRoom, status.empty() ? tile.Height : 17 * s}, 13 * s, theme.text, true);
            if (!status.empty()) drawText(g, status, {textX, tile.Y + 23 * s, textRoom, 16 * s}, 11 * s, on ? theme.accent : theme.dim);
        }
        const struct { wchar_t symbol; const wchar_t* name; int level; } sliders[] = {{0xE706, L"Display", brightness_}, {0xE767, L"Sound", volumeLevel_}};
        for (int i = 0; i < 2; i++) {
            const RectF card(kMargin * s, (238 + i * 62) * s, (kPanelWidth - 2 * kMargin) * s, 54 * s);
            fillRound(g, card, 11 * s, theme.card);
            const std::wstring label = std::wstring(sliders[i].name) + (sliders[i].level < 0 ? L"  (not available)" : L"");
            drawText(g, label, {card.X + 12 * s, card.Y + 5 * s, card.Width, 18 * s}, 12 * s, theme.text, true);
            const RectF track(card.X + 12 * s, card.Y + 28 * s, card.Width - 24 * s, 18 * s);
            fillRound(g, track, 9 * s, theme.line);
            if (sliders[i].level >= 0) fillRound(g, {track.X, track.Y, std::max(18 * s, track.Width * sliders[i].level / 100), track.Height}, 9 * s, theme.accent);
            drawSymbol(g, sliders[i].symbol, {track.X + 1 * s, track.Y, 18 * s, 18 * s}, 11 * s, sliders[i].level < 0 ? theme.dim : Color(255, 20, 20, 24));
        }
    });
}

void MenuBar::clickTile(int tile) {
    if (tile == kDark) {
        toggleDarkMode();
        drawPanel();
        return;
    }
    panel_.hide();
    if (tile == kWifi) openItem(L"ms-availablenetworks:");
    if (tile == kBluetooth) openItem(L"ms-settings:bluetooth");
    if (tile == kNight) openItem(L"ms-settings:nightlight");
    if (tile == kPicture) launchSelf(L"--next");
    if (tile == kSettings) launchSelf(L"--settings");
    if (tile == kTasks) launchSelf(L"--tasks");
    if (tile == kLock) LockWorkStation();
}

void MenuBar::dragSlider(int x) {
    const int level = std::clamp((int)((x / scale_ - kMargin - 12) * 100 / (kPanelWidth - 2 * kMargin - 24)), 0, 100);
    if (dragging_ == 1 && volumeLevel_ >= 0) writeVolume(volumeLevel_ = level);
    // Never all the way down, so the screen stays readable.
    if (dragging_ == 0 && brightness_ >= 0) writeBrightness(brightness_ = std::max(level, 5));
    drawPanel();
}

LRESULT MenuBar::handlePanel(UINT message, WPARAM w, LPARAM l, bool& handled) {
    handled = true;
    const int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
    switch (message) {
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE) {
            closedAt_ = GetTickCount64();
            panel_.hide();
        }
        return 0;
    case WM_KEYDOWN: if (w == VK_ESCAPE) panel_.hide(); return 0;
    case WM_LBUTTONDOWN:
        for (int i = 0; i < 2; i++) if (y >= (238 + i * 62) * scale_ && y < (292 + i * 62) * scale_) {
            dragging_ = i;
            SetCapture(panel_.window());
            dragSlider(x);
        }
        return 0;
    case WM_MOUSEMOVE: if (dragging_ >= 0) dragSlider(x); return 0;
    case WM_LBUTTONUP:
        if (dragging_ >= 0) {
            dragging_ = -1;
            ReleaseCapture();
            return 0;
        }
        for (int i = 0; i < kTileCount; i++) if (tileArea(i).Contains((float)x, (float)y)) {
            // The round button switches it, the text next to it opens Windows' own list.
            const bool button = x < tileArea(i).X + 42 * scale_;
            if (button && switching_ < 0 && ((i == kWifi && wifi_.present) || (i == kBluetooth && bluetooth_.present))) switchTile(i);
            else clickTile(i);
            break;
        }
        return 0;
    }
    handled = false;
    return 0;
}

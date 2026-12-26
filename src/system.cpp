#include <winsock2.h>
#include "app.h"
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <cwchar>

namespace {
ULONGLONG value(const FILETIME& t) { return ((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime; }

std::wstring className(HWND window) {
    wchar_t name[64] = L"";
    GetClassNameW(window, name, 64);
    return name;
}
}

const Stats& StatsSampler::sample() {
    FILETIME idle, kernel, user;
    GetSystemTimes(&idle, &kernel, &user);
    ULONGLONG total = value(kernel) + value(user);
    if (total_ && total > total_) current_.cpu = (int)(100 - 100 * (value(idle) - idle_) / (total - total_));
    idle_ = value(idle);
    total_ = total;

    MEMORYSTATUSEX memory{sizeof(memory)};
    GlobalMemoryStatusEx(&memory);
    current_.memory = memory.dwMemoryLoad;
    current_.memoryTotalGb = memory.ullTotalPhys / 1073741824.0;
    current_.memoryUsedGb = (memory.ullTotalPhys - memory.ullAvailPhys) / 1073741824.0;

    MIB_IF_TABLE2* table = nullptr;
    if (GetIfTable2(&table) == NO_ERROR) {
        ULONGLONG received = 0, sent = 0;
        for (ULONG i = 0; i < table->NumEntries; i++) {
            const auto& row = table->Table[i];
            // Filter and virtual interfaces repeat the traffic of the hardware one beneath them.
            if (!row.InterfaceAndOperStatusFlags.HardwareInterface || row.OperStatus != IfOperStatusUp) continue;
            received += row.InOctets;
            sent += row.OutOctets;
        }
        FreeMibTable(table);
        ULONGLONG now = GetTickCount64();
        double seconds = (now - tick_) / 1000.0;
        if (tick_ && seconds > 0 && received >= received_ && sent >= sent_) {
            current_.downBytesPerSecond = (received - received_) / seconds;
            current_.upBytesPerSecond = (sent - sent_) / seconds;
        }
        received_ = received;
        sent_ = sent;
        tick_ = now;
    }

    ULARGE_INTEGER available;
    if (GetDiskFreeSpaceExW(nullptr, &available, nullptr, nullptr)) current_.diskFreeGb = available.QuadPart / 1073741824.0;

    SYSTEM_POWER_STATUS power;
    if (GetSystemPowerStatus(&power)) {
        current_.battery = power.BatteryLifePercent <= 100 && !(power.BatteryFlag & 128) ? power.BatteryLifePercent : -1;
        current_.charging = power.ACLineStatus == 1;
    }
    return current_;
}

std::wstring formatRate(double bytes) {
    wchar_t text[32];
    if (bytes >= 1048576) swprintf(text, 32, L"%.1f MB/s", bytes / 1048576);
    else swprintf(text, 32, L"%.0f KB/s", bytes / 1024);
    return text;
}

DesktopHost findDesktopHost() {
    HWND progman = FindWindowW(L"Progman", nullptr);
    // Undocumented but long-standing: asks Explorer to create the layer behind the desktop icons.
    SendMessageTimeoutW(progman, 0x052C, 0xD, 1, SMTO_NORMAL, 1000, nullptr);

    if (HWND icons = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr)) {
        // Windows 11 24H2 and later draw icons and wallpaper as children of Progman itself.
        if (GetWindowLongPtrW(progman, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) return {progman, icons};
    }
    HWND behind = nullptr;
    EnumWindows([](HWND window, LPARAM result) -> BOOL {
        if (!FindWindowExW(window, nullptr, L"SHELLDLL_DefView", nullptr)) return TRUE;
        *(HWND*)result = FindWindowExW(nullptr, window, L"WorkerW", nullptr);
        return *(HWND*)result == nullptr;
    }, (LPARAM)&behind);
    return {behind ? behind : progman, nullptr};
}

void attachToDesktop(HWND window, const DesktopHost& host, const RECT& screenRect) {
    if (GetParent(window) != host.parent) {
        SetWindowLongPtrW(window, GWL_STYLE, (GetWindowLongPtrW(window, GWL_STYLE) & ~WS_POPUP) | WS_CHILD);
        SetParent(window, host.parent);
    }
    RECT rect = screenRect;
    MapWindowPoints(nullptr, host.parent, (POINT*)&rect, 2);
    SetWindowPos(window, host.icons ? host.icons : HWND_TOP, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void restoreStaticWallpaper() {
    wchar_t path[MAX_PATH] = L"";
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
    SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, path, 0);
}

std::vector<MonitorInfo> listMonitors() {
    std::vector<MonitorInfo> monitors;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR handle, HDC, LPRECT, LPARAM out) -> BOOL {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        GetMonitorInfoW(handle, &info);
        UINT dpi = 96, unused;
        GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &dpi, &unused);
        ((std::vector<MonitorInfo>*)out)->push_back({info.szDevice, info.rcMonitor, info.rcWork, dpi});
        return TRUE;
    }, (LPARAM)&monitors);
    return monitors;
}

std::vector<bool> coveredMonitors(const std::vector<MonitorInfo>& monitors) {
    struct Context {
        const std::vector<MonitorInfo>& monitors;
        std::vector<bool> covered;
    } context{monitors, std::vector<bool>(monitors.size())};

    EnumWindows([](HWND window, LPARAM param) -> BOOL {
        auto& c = *(Context*)param;
        if (!IsWindowVisible(window) || IsIconic(window)) return TRUE;
        LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
        if (style & (WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW)) return TRUE;
        BYTE alpha = 255;
        DWORD flags = 0;
        if ((style & WS_EX_LAYERED) && GetLayeredWindowAttributes(window, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha < 255) return TRUE;
        DWORD cloaked = 0;
        DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        auto name = className(window);
        if (cloaked || name == L"Progman" || name == L"WorkerW" || name == L"Shell_TrayWnd") return TRUE;
        RECT rect;
        if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect)))) return TRUE;
        for (size_t i = 0; i < c.monitors.size(); i++) {
            const RECT& work = c.monitors[i].work;
            if (rect.left <= work.left && rect.top <= work.top && rect.right >= work.right && rect.bottom >= work.bottom) c.covered[i] = true;
        }
        return TRUE;
    }, (LPARAM)&context);
    return context.covered;
}

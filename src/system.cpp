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

    // Only the connection in use is read; listing every adapter takes many times longer.
    const ULONGLONG now = GetTickCount64();
    if (!route_ || now - routeAt_ > 3000) {
        routeAt_ = now;
        // Which connection leads to the internet. This only looks at the routing table; nothing is sent.
        DWORD route = 0;
        if (GetBestInterface(0x08080808, &route) != NO_ERROR) route = 0;
        if (route != route_) tick_ = 0;
        route_ = current_.route = route;
    }
    MIB_IF_ROW2 row{};
    row.InterfaceIndex = route_;
    current_.downBytesPerSecond = current_.upBytesPerSecond = 0;
    current_.wired = false;
    if (route_ && GetIfEntry2(&row) == NO_ERROR) {
        current_.wired = row.Type == IF_TYPE_ETHERNET_CSMACD && row.InterfaceAndOperStatusFlags.HardwareInterface && row.PhysicalMediumType != NdisPhysicalMediumBluetooth;
        // Window changes can ask again within a fraction of a second, which is too short to measure a speed.
        if (tick_ && now - tick_ < 700) {
            current_.downBytesPerSecond = down_;
            current_.upBytesPerSecond = up_;
        } else {
            const double seconds = (now - tick_) / 1000.0;
            const bool known = tick_ && row.InOctets >= received_ && row.OutOctets >= sent_;
            current_.downBytesPerSecond = down_ = known ? (row.InOctets - received_) / seconds : 0;
            current_.upBytesPerSecond = up_ = known ? (row.OutOctets - sent_) / seconds : 0;
            received_ = row.InOctets;
            sent_ = row.OutOctets;
            tick_ = now;
        }
    } else tick_ = 0;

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

std::vector<Screen> screens() {
    std::vector<Screen> all;
#ifdef WISPDESK_TEST
    // Tests can cut one monitor into several. A file says how: "left,top,right,bottom,percent;..."
    wchar_t text[400] = L"", path[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"WISPDESK_SCREENS", path, MAX_PATH);
    if (FILE* file = _wfopen(path, L"r")) {
        fgetws(text, 400, file);
        fclose(file);
    }
    for (const wchar_t* at = text; at && *at; at = wcschr(at, L';'), at = at ? at + 1 : nullptr) {
        Screen s;
        int percent = 100;
        if (swscanf(at, L"%ld,%ld,%ld,%ld,%d", &s.area.left, &s.area.top, &s.area.right, &s.area.bottom, &percent) != 5) break;
        s.work = s.area;
        s.work.top += 60 * percent / 100;
        s.scale = percent / 100.f;
        all.push_back(s);
    }
    if (!all.empty()) return all;
#endif
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM out) -> BOOL {
        auto& list = *(std::vector<Screen>*)out;
        MONITORINFO info{sizeof(info)};
        UINT x = 96, y = 96;
        if (!GetMonitorInfoW(monitor, &info)) return TRUE;
        GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y);
        Screen s;
        s.area = info.rcMonitor;
        s.work = info.rcWork;
        s.scale = x / 96.f;
        list.insert(info.dwFlags & MONITORINFOF_PRIMARY ? list.begin() : list.end(), s);
        return TRUE;
    }, (LPARAM)&all);
    // Windows reports no monitor at all for a moment while one is being plugged in.
    if (all.empty()) {
        Screen s;
        s.area = s.work = {0, 0, std::max(640, GetSystemMetrics(SM_CXSCREEN)), std::max(480, GetSystemMetrics(SM_CYSCREEN))};
        all.push_back(s);
    }
    return all;
}

void readCoverage(std::vector<Screen>& all) {
    for (auto& s : all) s.covered = s.fullScreen = false;
    EnumWindows([](HWND window, LPARAM param) -> BOOL {
        if (!IsWindowVisible(window) || IsIconic(window) || (GetWindowLongPtrW(window, GWL_EXSTYLE) & (WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW))) return TRUE;
        DWORD cloaked = 0;
        DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        const auto name = className(window);
        if (cloaked || name == L"Progman" || name == L"WorkerW" || name == L"Shell_TrayWnd") return TRUE;
        RECT rect;
        if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect)))) return TRUE;
        const auto contains = [&](const RECT& r) { return rect.left <= r.left && rect.top <= r.top && rect.right >= r.right && rect.bottom >= r.bottom; };
        for (auto& s : *(std::vector<Screen>*)param) {
            if (contains(s.work)) s.covered = true;
            if (contains(s.area) && window == GetForegroundWindow()) s.fullScreen = true;
        }
        return TRUE;
    }, (LPARAM)&all);
}

void snapWindow(HWND window, Snap where) {
    const auto name = className(window);
    if (!window || name == L"Progman" || name == L"WorkerW" || !(GetWindowLongPtrW(window, GWL_STYLE) & WS_CAPTION)) return;
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
    if (where == Snap::Fill) {
        ShowWindowAsync(window, IsZoomed(window) ? SW_RESTORE : SW_MAXIMIZE);
        return;
    }
    if (IsZoomed(window) || IsIconic(window)) ShowWindow(window, SW_RESTORE);
    RECT area = monitor.rcWork, outer, frame;
    const LONG middleX = (area.left + area.right) / 2, middleY = (area.top + area.bottom) / 2;
    GetWindowRect(window, &outer);
    if (where == Snap::Center) {
        const LONG w = outer.right - outer.left, h = outer.bottom - outer.top;
        SetWindowPos(window, nullptr, middleX - w / 2, middleY - h / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
        return;
    }
    if (where == Snap::Left) area.right = middleX;
    if (where == Snap::Right) area.left = middleX;
    if (where == Snap::Top) area.bottom = middleY;
    if (where == Snap::Bottom) area.top = middleY;
    // Windows adds invisible resize borders around the frame people see.
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame)))) {
        area.left -= frame.left - outer.left;
        area.top -= frame.top - outer.top;
        area.right += outer.right - frame.right;
        area.bottom += outer.bottom - frame.bottom;
    }
    SetWindowPos(window, nullptr, area.left, area.top, area.right - area.left, area.bottom - area.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

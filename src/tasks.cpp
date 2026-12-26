#include "app.h"
#include "look.h"
#include "resource.h"
#include "ui.h"
#include <windowsx.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <map>
#include <cwchar>

using Gdiplus::Color;

namespace {
enum Id { kList = 100, kSummary, kEnd };

struct Process {
    DWORD id = 0;
    std::wstring name;
    ULONGLONG started = 0, cpuTime = 0;
    double cpu = 0;
    SIZE_T memory = 0;
};

ULONGLONG value(const FILETIME& t) { return ((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime; }

class TaskWindow {
public:
    int run(HINSTANCE instance);

private:
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    void create();
    void layout();
    void refresh();
    void sort();
    void endSelected();
    int px(int v) const { return MulDiv(v, dpi_, 96); }
    HWND item(int id) const { return GetDlgItem(window_, id); }

    HINSTANCE instance_ = nullptr;
    HWND window_ = nullptr;
    HFONT font_ = nullptr;
    COLORREF back_ = 0;
    HBRUSH brush_ = nullptr;
    int dpi_ = 96, column_ = 3;
    bool descending_ = true;
    std::vector<Process> processes_;
    std::map<DWORD, Process> previous_;
    ULONGLONG lastTick_ = 0;
    StatsSampler sampler_;
};

void TaskWindow::create() {
    dpi_ = GetDpiForWindow(window_);
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi_);
    font_ = CreateFontIndirectW(&metrics.lfMessageFont);
    auto add = [&](const wchar_t* type, const wchar_t* text, DWORD style, int id) {
        HWND h = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, window_, (HMENU)(INT_PTR)id, instance_, nullptr);
        SendMessageW(h, WM_SETFONT, (WPARAM)font_, FALSE);
        return h;
    };
    add(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, kSummary);
    HWND list = add(WC_LISTVIEWW, L"Processes", LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP, kList);
    SetWindowTheme(list, L"DarkMode_Explorer", nullptr);
    SetWindowTheme(ListView_GetHeader(list), L"DarkMode_ItemsView", nullptr);
    SetWindowTheme(window_, L"DarkMode_Explorer", nullptr);
    // The column titles report to the list, not to this window, so their colour is set from there.
    SetWindowSubclass(list, [](HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) -> LRESULT {
        if (m == WM_NOTIFY && ((NMHDR*)l)->code == NM_CUSTOMDRAW) {
            auto* draw = (NMCUSTOMDRAW*)l;
            if (draw->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            SetTextColor(draw->hdc, RGB(170, 172, 182));
            return CDRF_DODEFAULT;
        }
        return DefSubclassProc(h, m, w, l);
    }, 1, 0);
    ListView_SetBkColor(list, back_);
    ListView_SetTextBkColor(list, back_);
    ListView_SetTextColor(list, RGB(240, 240, 244));
    ListView_SetExtendedListViewStyle(list, LVS_EX_DOUBLEBUFFER | LVS_EX_FULLROWSELECT);
    const struct { const wchar_t* text; int width; int format; } columns[] = {
        {L"Name", 260, LVCFMT_LEFT}, {L"PID", 70, LVCFMT_RIGHT}, {L"CPU", 70, LVCFMT_RIGHT}, {L"Memory", 100, LVCFMT_RIGHT}};
    for (int i = 0; i < 4; i++) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        column.fmt = columns[i].format;
        column.cx = px(columns[i].width);
        column.pszText = (PWSTR)columns[i].text;
        ListView_InsertColumn(list, i, &column);
    }
    SetWindowTheme(add(L"BUTTON", L"End task", BS_PUSHBUTTON | WS_TABSTOP, kEnd), L"DarkMode_Explorer", nullptr);
    layout();
    refresh();
    SetTimer(window_, 1, 1500, nullptr);
}

void TaskWindow::layout() {
    RECT area;
    GetClientRect(window_, &area);
    const int m = px(12);
    MoveWindow(item(kSummary), m, m, area.right - 2 * m, px(20), TRUE);
    MoveWindow(item(kList), m, m + px(26), area.right - 2 * m, area.bottom - 3 * m - px(56), TRUE);
    MoveWindow(item(kEnd), area.right - m - px(100), area.bottom - m - px(30), px(100), px(30), TRUE);
}

void TaskWindow::refresh() {
    DWORD selected = 0;
    HWND list = item(kList);
    const int index = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    if (index >= 0 && index < (int)processes_.size()) selected = processes_[index].id;

    SYSTEM_INFO system;
    GetSystemInfo(&system);
    const ULONGLONG now = GetTickCount64();
    const double available = (now - lastTick_) * 10000.0 * system.dwNumberOfProcessors;
    std::map<DWORD, Process> current;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (!entry.th32ProcessID) continue;
        Process p;
        p.id = entry.th32ProcessID;
        p.name = entry.szExeFile;
        if (HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p.id)) {
            FILETIME created, exited, kernel, user;
            if (GetProcessTimes(handle, &created, &exited, &kernel, &user)) {
                p.started = value(created);
                p.cpuTime = value(kernel) + value(user);
            }
            PROCESS_MEMORY_COUNTERS memory{};
            if (GetProcessMemoryInfo(handle, &memory, sizeof(memory))) p.memory = memory.WorkingSetSize;
            CloseHandle(handle);
        }
        auto before = previous_.find(p.id);
        if (lastTick_ && before != previous_.end() && before->second.started == p.started && available > 0) p.cpu = 100.0 * (p.cpuTime - before->second.cpuTime) / available;
        current[p.id] = p;
    }
    CloseHandle(snapshot);
    previous_ = current;
    lastTick_ = now;
    processes_.clear();
    for (auto& [id, p] : current) processes_.push_back(p);
    sort();

    ListView_SetItemCountEx(list, processes_.size(), LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL);
    ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    for (size_t i = 0; selected && i < processes_.size(); i++)
        if (processes_[i].id == selected) ListView_SetItemState(list, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    InvalidateRect(list, nullptr, FALSE);

    const Stats& s = sampler_.sample();
    wchar_t text[200];
    swprintf(text, 200, L"CPU %d%%     Memory %.1f of %.1f GB (%d%%)     \u2193 %ls  \u2191 %ls     %d processes", s.cpu, s.memoryUsedGb, s.memoryTotalGb, s.memory,
             formatRate(s.downBytesPerSecond).c_str(), formatRate(s.upBytesPerSecond).c_str(), (int)processes_.size());
    SetWindowTextW(item(kSummary), text);
}

void TaskWindow::sort() {
    std::ranges::stable_sort(processes_, [this](const Process& x, const Process& y) {
        const Process &a = descending_ ? y : x, &b = descending_ ? x : y;
        if (column_ == 0) return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
        if (column_ == 1) return a.id < b.id;
        if (column_ == 2) return a.cpu < b.cpu;
        return a.memory < b.memory;
    });
}

void TaskWindow::endSelected() {
    const int index = ListView_GetNextItem(item(kList), -1, LVNI_SELECTED);
    if (index < 0 || index >= (int)processes_.size()) return;
    const Process target = processes_[index];
    const std::wstring question = L"End " + target.name + L" (PID " + std::to_wstring(target.id) + L")?\n\nAnything unsaved in it will be lost.";
    if (MessageBoxW(window_, question.c_str(), L"End task", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;

    HANDLE handle = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, target.id);
    FILETIME created{}, exited, kernel, user;
    BOOL critical = FALSE;
    const wchar_t* problem = nullptr;
    if (!handle) problem = L"Windows did not allow this. The process may belong to the system or run as administrator.";
    // The PID may have been reused while the question was open.
    else if (!GetProcessTimes(handle, &created, &exited, &kernel, &user) || value(created) != target.started) problem = L"That process has already closed.";
    else if (IsProcessCritical(handle, &critical) && critical) problem = L"Windows needs this process to keep running, so it was left alone.";
    else if (!TerminateProcess(handle, 1)) problem = L"Windows could not end this process.";
    if (handle) CloseHandle(handle);
    if (problem) MessageBoxW(window_, problem, L"End task", MB_ICONINFORMATION);
    refresh();
}

LRESULT TaskWindow::handle(UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_CREATE: create(); return 0;
    case WM_SIZE: layout(); return 0;
    case WM_TIMER: refresh(); return 0;
    case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {px(460), px(320)}; return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: SetBkMode((HDC)w, TRANSPARENT); SetTextColor((HDC)w, RGB(200, 202, 210)); return (LRESULT)brush_;
    case WM_COMMAND: if (LOWORD(w) == kEnd) endSelected(); return 0;
    case WM_NOTIFY: {
        auto* header = (NMHDR*)l;
        if (header->idFrom != kList) return 0;
        if (header->code == LVN_GETDISPINFOW) {
            auto& entry = ((NMLVDISPINFOW*)l)->item;
            if (!(entry.mask & LVIF_TEXT) || entry.iItem >= (int)processes_.size()) return 0;
            const Process& p = processes_[entry.iItem];
            if (entry.iSubItem == 0) wcsncpy_s(entry.pszText, entry.cchTextMax, p.name.c_str(), _TRUNCATE);
            if (entry.iSubItem == 1) swprintf(entry.pszText, entry.cchTextMax, L"%lu", p.id);
            if (entry.iSubItem == 2) swprintf(entry.pszText, entry.cchTextMax, L"%.1f%%", p.cpu);
            if (entry.iSubItem == 3) swprintf(entry.pszText, entry.cchTextMax, L"%.1f MB", p.memory / 1048576.0);
        }
        if (header->code == LVN_COLUMNCLICK) {
            const int clicked = ((NMLISTVIEW*)l)->iSubItem;
            descending_ = clicked == column_ ? !descending_ : clicked >= 2;
            column_ = clicked;
            sort();
            InvalidateRect(item(kList), nullptr, FALSE);
        }
        if (header->code == LVN_KEYDOWN && ((NMLVKEYDOWN*)l)->wVKey == VK_DELETE) endSelected();
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window_, message, w, l);
}

LRESULT CALLBACK TaskWindow::proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto* self = (TaskWindow*)((CREATESTRUCTW*)l)->lpCreateParams;
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto* self = (TaskWindow*)GetWindowLongPtrW(window, GWLP_USERDATA);
    return self ? self->handle(message, w, l) : DefWindowProcW(window, message, w, l);
}

int TaskWindow::run(HINSTANCE instance) {
    constexpr wchar_t name[] = L"WispdeskTasks";
    if (HWND open = FindWindowW(name, nullptr)) {
        SetForegroundWindow(open);
        return 0;
    }
    instance_ = instance;
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASSEXW c{sizeof(c)};
    c.lpfnWndProc = proc;
    c.hInstance = instance;
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    const Color panel = currentTheme().panel;
    back_ = RGB(panel.GetR(), panel.GetG(), panel.GetB());
    brush_ = CreateSolidBrush(back_);
    c.hbrBackground = brush_;
    c.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    c.lpszClassName = name;
    RegisterClassExW(&c);
    const int dpi = GetDpiForSystem();
    CreateWindowExW(0, name, L"Activity Monitor", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(600, dpi, 96), MulDiv(640, dpi, 96),
                    nullptr, nullptr, instance, this);
    darkTitleBar(window_);
    ShowWindow(window_, SW_SHOW);
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(window_, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
}

int showTasks(HINSTANCE instance) { return TaskWindow().run(instance); }

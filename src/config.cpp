#include "app.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <taskschd.h>
#include <wrl/client.h>
#include <algorithm>

namespace {
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

std::wstring iniPath() { return dataDirectory() + L"\\settings.ini"; }

std::wstring readText(const wchar_t* section, const wchar_t* key, const wchar_t* fallback) {
    std::wstring value(32768, L'\0');
    value.resize(GetPrivateProfileStringW(section, key, fallback, value.data(), (DWORD)value.size(), iniPath().c_str()));
    return value;
}

int readInt(const wchar_t* key, int fallback, int low, int high) {
    return std::clamp((int)GetPrivateProfileIntW(L"desktop", key, fallback, iniPath().c_str()), low, high);
}

void write(const wchar_t* section, const wchar_t* key, const std::wstring& value) {
    WritePrivateProfileStringW(section, key, value.c_str(), iniPath().c_str());
}

// The profile API only keeps Unicode paths intact when the file already starts with a UTF-16 mark.
void createFile() {
    HANDLE file = CreateFileW(iniPath().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const wchar_t mark = 0xFEFF;
    DWORD written;
    WriteFile(file, &mark, sizeof(mark), &written, nullptr);
    CloseHandle(file);
}

std::vector<std::wstring> readList(const wchar_t* section) {
    std::vector<std::wstring> items;
    for (int i = 0;; i++) {
        auto item = readText(section, std::to_wstring(i).c_str(), L"");
        if (item.empty()) return items;
        items.push_back(item);
    }
}

std::vector<std::wstring> defaultDock() {
    wchar_t windows[MAX_PATH], browser[1024];
    GetWindowsDirectoryW(windows, MAX_PATH);
    std::vector<std::wstring> items{std::wstring(windows) + L"\\explorer.exe"};
    DWORD length = 1024;
    if (SUCCEEDED(AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_EXECUTABLE, L"https", L"open", browser, &length)) && PathFileExistsW(browser)) items.push_back(browser);
    items.push_back(L"shell:AppsFolder\\windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel");
    return items;
}

void writeList(const wchar_t* section, const std::vector<std::wstring>& items) {
    WritePrivateProfileStringW(section, nullptr, nullptr, iniPath().c_str());
    for (size_t i = 0; i < items.size(); i++) write(section, std::to_wstring(i).c_str(), items[i]);
}

using Microsoft::WRL::ComPtr;

struct Text {
    explicit Text(const std::wstring& s) : value(SysAllocString(s.c_str())) {}
    ~Text() { SysFreeString(value); }
    Text(const Text&) = delete;
    BSTR value;
};

std::wstring environment(const wchar_t* name) {
    wchar_t value[512] = L"";
    GetEnvironmentVariableW(name, value, 512);
    return value;
}

// Tasks are shared by everyone on the PC, so each person's has their name in it.
std::wstring taskName() { return std::wstring(kAppName) + L" " + environment(L"USERNAME"); }

ComPtr<ITaskFolder> taskFolder() {
    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> folder;
    VARIANT none{};
    if (FAILED(CoCreateInstance(__uuidof(TaskScheduler), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service))) || FAILED(service->Connect(none, none, none, none))) return nullptr;
    service->GetFolder(Text(L"\\").value, &folder);
    return folder;
}

std::wstring escaped(const std::wstring& text) {
    std::wstring out;
    for (wchar_t c : text) out += c == L'&' ? L"&amp;" : c == L'<' ? L"&lt;" : c == L'>' ? L"&gt;" : std::wstring(1, c);
    return out;
}

// Windows holds back programs in the Run key after signing in. A task of the user's own starts at once and needs no administrator.
bool createTask(const std::wstring& exe) {
    const auto folder = taskFolder();
    if (!folder) return false;
    const std::wstring user = escaped(environment(L"USERDOMAIN") + L"\\" + environment(L"USERNAME"));
    const std::wstring xml = L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
        L"<RegistrationInfo><Description>Starts Wispdesk when you sign in.</Description></RegistrationInfo>"
        L"<Triggers><LogonTrigger><UserId>" + user + L"</UserId></LogonTrigger></Triggers>"
        L"<Principals><Principal id=\"Author\"><UserId>" + user + L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>LeastPrivilege</RunLevel></Principal></Principals>"
        // Without these, Windows would skip it on battery, end it after three days and run it at low priority.
        L"<Settings><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>"
        L"<ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>4</Priority></Settings>"
        L"<Actions Context=\"Author\"><Exec><Command>" + escaped(exe) + L"</Command><Arguments>--background</Arguments></Exec></Actions></Task>";
    VARIANT none{};
    ComPtr<IRegisteredTask> task;
    return SUCCEEDED(folder->RegisterTask(Text(taskName()).value, Text(xml).value, TASK_CREATE_OR_UPDATE, none, none, TASK_LOGON_INTERACTIVE_TOKEN, none, &task));
}

bool hasTask() {
    const auto folder = taskFolder();
    ComPtr<IRegisteredTask> task;
    VARIANT_BOOL enabled = VARIANT_FALSE;
    return folder && SUCCEEDED(folder->GetTask(Text(taskName()).value, &task)) && SUCCEEDED(task->get_Enabled(&enabled)) && enabled;
}

int startsKnown = -1;  // asking takes a moment, and the settings window asks each time it is painted
}

void Config::adoptTaskbarPins() {
    auto items = taskbarPins();
    if (items.empty()) return;
    for (const auto& old : dock) if (std::ranges::none_of(items, [&](auto& i) { return !_wcsicmp(i.c_str(), old.c_str()); })) items.push_back(old);
    dock = std::move(items);
}

std::wstring dataDirectory() {
    static const std::wstring dir = [] {
        PWSTR base = nullptr;
        std::wstring path;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &base))) path = std::wstring(base) + L"\\" + kAppName;
        CoTaskMemFree(base);
#ifdef WISPDESK_TEST
        // Tests and recordings can keep their own settings.
        wchar_t own[MAX_PATH] = L"";
        if (GetEnvironmentVariableW(L"WISPDESK_DATA", own, MAX_PATH)) path = own;
#endif
        CreateDirectoryW(path.c_str(), nullptr);
        return path;
    }();
    return dir;
}

void Config::load() {
    picture = readText(L"desktop", L"picture", L"");
    genre = readText(L"desktop", L"genre", L"");
    shuffleMinutes = readInt(L"shuffleMinutes", 0, 0, 10080);
    menuBar = readInt(L"menuBar", 1, 0, 1);
    showDock = readInt(L"showDock", 1, 0, 1);
    dockAutoHide = readInt(L"dockAutoHide", 1, 0, 1);
    hideTaskbar = readInt(L"hideTaskbar", 1, 0, 1);
    ownKeys = readInt(L"ownKeys", 1, 0, 1);
    clock = readInt(L"clock", 1, 0, 1);
    followTime = readInt(L"followTime", 1, 0, 1);
    clockStyle = readInt(L"clockStyle", -1, -1, 2);
    snapKeys = readInt(L"snapKeys", 1, 0, 1);
    library = readList(L"library");
    dock = readInt(L"dockChosen", 0, 0, 1) ? readList(L"dock") : defaultDock();
    if (!readInt(L"pinsAdopted", 0, 0, 1)) {
        adoptTaskbarPins();
        saveDock(dock);
    }
}

void Config::save() const {
    createFile();
    write(L"desktop", L"picture", picture);
    write(L"desktop", L"genre", genre);
    const std::pair<const wchar_t*, int> numbers[] = {{L"shuffleMinutes", shuffleMinutes}, {L"menuBar", menuBar}, {L"showDock", showDock},
                                                      {L"dockAutoHide", dockAutoHide}, {L"hideTaskbar", hideTaskbar}, {L"ownKeys", ownKeys}, {L"clock", clock}, {L"followTime", followTime}, {L"clockStyle", clockStyle}, {L"snapKeys", snapKeys}};
    for (auto& [key, value] : numbers) write(L"desktop", key, std::to_wstring(value));
    writeList(L"library", library);
    // The dock has its own saveDock(), so that a window opened earlier can't bring back an old order.
}

void Config::saveDock(const std::vector<std::wstring>& items) {
    createFile();
    writeList(L"dock", items);
    write(L"desktop", L"dockChosen", L"1");
    write(L"desktop", L"pinsAdopted", L"1");
}

void Config::savePicture(const std::wstring& picture) {
    if (!PathFileExistsW(iniPath().c_str())) {
        Config fresh;
        fresh.load();
        fresh.save();
    }
    write(L"desktop", L"picture", picture);
}

void setTaskbarHidden(bool hidden) {
    static const wchar_t key[] = L"taskbarStateBefore";
    HWND main = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!main) return;
    const int before = readInt(key, -1, -1, 3);
    if (hidden) taskbarPeeking = false;
    if (!hidden && before < 0) return;
    APPBARDATA data{};
    data.cbSize = sizeof(data);
    data.hWnd = main;
    // The old state is kept on disk so that it can be restored even after a crash.
    if (hidden && before < 0) write(L"desktop", key, std::to_wstring(SHAppBarMessage(ABM_GETSTATE, &data)));
    data.lParam = hidden ? ABS_AUTOHIDE : before;
    if (!hidden || before < 0) SHAppBarMessage(ABM_SETSTATE, &data);
    const int show = hidden ? SW_HIDE : SW_SHOWNA;
    if (IsWindowVisible(main) == hidden) ShowWindow(main, show);
    for (HWND other = nullptr; (other = FindWindowExW(nullptr, other, L"Shell_SecondaryTrayWnd", nullptr));) ShowWindow(other, show);
    if (!hidden) WritePrivateProfileStringW(L"desktop", key, nullptr, iniPath().c_str());
}

void peekTaskbar() {
    taskbarPeeking = true;
    ShowWindow(FindWindowW(L"Shell_TrayWnd", nullptr), SW_SHOWNA);
    // Windows' own shortcut for the notification icons (Win+B) also slides the bar into view.
    INPUT keys[4]{};
    const WORD codes[] = {VK_LWIN, 'B', 'B', VK_LWIN};
    for (int i = 0; i < 4; i++) {
        keys[i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = codes[i];
        keys[i].ki.dwFlags = i > 1 ? KEYEVENTF_KEYUP : 0;
    }
    SendInput(4, keys, sizeof(INPUT));
}

bool inRunKey() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kAppName, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

bool startsWithWindows() {
    if (startsKnown < 0) startsKnown = inRunKey() || hasTask();
    return startsKnown;
}

void setStartsWithWindows(bool enabled) {
    startsKnown = -1;
    if (!enabled) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kAppName);
        if (const auto folder = taskFolder()) folder->DeleteTask(Text(taskName()).value, 0);
        return;
    }
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (createTask(exe)) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kAppName);
        return;
    }
    // Some workplaces don't allow tasks; the Run key is slower but always there.
    std::wstring command = L"\"" + std::wstring(exe) + L"\" --background";
    RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kAppName, REG_SZ, command.c_str(), (DWORD)((command.size() + 1) * sizeof(wchar_t)));
}

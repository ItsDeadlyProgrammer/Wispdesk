#include "app.h"
#include <shlobj.h>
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
    return std::clamp((int)GetPrivateProfileIntW(L"general", key, fallback, iniPath().c_str()), low, high);
}

void write(const wchar_t* section, const wchar_t* key, const std::wstring& value) {
    WritePrivateProfileStringW(section, key, value.c_str(), iniPath().c_str());
}
}

std::wstring dataDirectory() {
    static const std::wstring dir = [] {
        PWSTR base = nullptr;
        std::wstring path;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &base))) path = std::wstring(base) + L"\\" + kAppName;
        CoTaskMemFree(base);
        CreateDirectoryW(path.c_str(), nullptr);
        return path;
    }();
    return dir;
}

void Config::load() {
    wallpaper = readText(L"general", L"wallpaper", wallpaper.c_str());
    fps = readInt(L"fps", fps, 5, 240);
    renderScale = readInt(L"renderScale", renderScale, 25, 100);
    speed = readInt(L"speed", speed, 10, 400);
    volume = readInt(L"volume", volume, 0, 100);
    shuffleMinutes = readInt(L"shuffleMinutes", shuffleMinutes, 0, 1440);
    fit = (Fit)readInt(L"fit", (int)fit, 0, 2);
    battery = (BatteryMode)readInt(L"battery", (int)battery, 0, 2);
    pauseWhenCovered = readInt(L"pauseWhenCovered", pauseWhenCovered, 0, 1);
    clock = readInt(L"clock", clock, 0, 1);
    stats = readInt(L"stats", stats, 0, 1);
    taskbarStats = readInt(L"taskbarStats", taskbarStats, 0, 1);

    library.clear();
    int count = readInt(L"libraryCount", 0, 0, 1000);
    for (int i = 0; i < count; i++) {
        auto path = readText(L"library", std::to_wstring(i).c_str(), L"");
        if (!path.empty()) library.push_back(path);
    }
    perMonitor.clear();
    auto keys = readText(L"monitors", nullptr, L"");
    for (size_t start = 0; start < keys.size();) {
        std::wstring key = keys.c_str() + start;
        start += key.size() + 1;
        if (!key.empty()) perMonitor[key] = readText(L"monitors", key.c_str(), L"");
    }
}

void Config::save() const {
    // The profile API only keeps Unicode paths intact when the file already starts with a UTF-16 mark.
    HANDLE file = CreateFileW(iniPath().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        const wchar_t mark = 0xFEFF;
        DWORD written;
        WriteFile(file, &mark, sizeof(mark), &written, nullptr);
        CloseHandle(file);
    }
    write(L"general", L"wallpaper", wallpaper);
    const std::pair<const wchar_t*, int> numbers[] = {
        {L"fps", fps}, {L"renderScale", renderScale}, {L"speed", speed}, {L"volume", volume},
        {L"shuffleMinutes", shuffleMinutes}, {L"fit", (int)fit}, {L"battery", (int)battery},
        {L"pauseWhenCovered", pauseWhenCovered}, {L"clock", clock}, {L"stats", stats},
        {L"taskbarStats", taskbarStats}, {L"libraryCount", (int)library.size()},
    };
    for (auto& [key, value] : numbers) write(L"general", key, std::to_wstring(value));
    WritePrivateProfileStringW(L"library", nullptr, nullptr, iniPath().c_str());
    for (size_t i = 0; i < library.size(); i++) write(L"library", std::to_wstring(i).c_str(), library[i]);
    WritePrivateProfileStringW(L"monitors", nullptr, nullptr, iniPath().c_str());
    for (auto& [device, source] : perMonitor) write(L"monitors", device.c_str(), source);
}

const std::wstring& Config::forMonitor(const std::wstring& device) const {
    auto it = perMonitor.find(device);
    return it == perMonitor.end() || it->second.empty() ? wallpaper : it->second;
}

bool startsWithWindows() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kAppName, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void setStartsWithWindows(bool enabled) {
    if (!enabled) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kAppName);
        return;
    }
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(exe) + L"\" --background";
    RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kAppName, REG_SZ, command.c_str(), (DWORD)((command.size() + 1) * sizeof(wchar_t)));
}

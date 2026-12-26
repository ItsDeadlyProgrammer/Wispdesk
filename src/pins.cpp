#include "app.h"
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <propkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <string_view>

using Microsoft::WRL::ComPtr;

namespace {
// What a taskbar shortcut opens. Shortcuts with their own icon or arguments are kept as they are.
std::wstring targetOf(const std::wstring& shortcut) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    wchar_t path[1024] = L"", icon[1024] = L"", expanded[1024] = L"", arguments[1024] = L"";
    int index = 0;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link.As(&file)) || FAILED(file->Load(shortcut.c_str(), STGM_READ))) return L"";
    link->GetPath(path, 1024, nullptr, 0);
    link->GetIconLocation(icon, 1024, &index);
    link->GetArguments(arguments, 1024);
    ExpandEnvironmentStringsW(icon, expanded, 1024);
    if (!*path) {
        // File Explorer's own shortcut names no program
        GetWindowsDirectoryW(path, 1024);
        const std::wstring name = PathFindFileNameW(shortcut.c_str());
        return name.starts_with(L"File Explorer") ? std::wstring(path) + L"\\explorer.exe" : shortcut;
    }
    const bool program = !_wcsicmp(PathFindExtensionW(path), L".exe") && PathFileExistsW(path);
    // Browsers add a profile and a profile picture to their shortcut. Web apps and shortcuts with an icon of their own stay as they are.
    const std::wstring_view look = expanded;
    const bool ownIcon = look.empty() ? !*arguments : !_wcsicmp(expanded, path) || look.ends_with(L" Profile.ico");
    return program && ownIcon ? path : shortcut;
}
}

bool sameItem(const std::wstring& a, const std::wstring& b) { return !_wcsicmp(a.c_str(), b.c_str()); }

std::wstring dockItem(const std::wstring& source) {
    if (!_wcsicmp(PathFindExtensionW(source.c_str()), L".lnk")) return targetOf(source);
    // Store apps have an id with '!'. The others are Start menu shortcuts, which open windows only know by their program.
    if (!source.starts_with(L"shell:AppsFolder\\") || source.contains(L'!')) return source;
    ComPtr<IShellItem2> item;
    if (FAILED(SHCreateItemFromParsingName(source.c_str(), nullptr, IID_PPV_ARGS(&item)))) return source;
    PWSTR path = nullptr, arguments = nullptr;
    item->GetString(PKEY_Link_TargetParsingPath, &path);
    item->GetString(PKEY_Link_Arguments, &arguments);
    // Browsers note where they were started from, which changes nothing. Web apps have arguments that matter.
    const std::wstring_view extra = arguments ? arguments : L"";
    const bool plain = extra.empty() || (extra.starts_with(L"--source-shortcut-location=") && !extra.contains(L' '));
    const bool program = path && !_wcsicmp(PathFindExtensionW(path), L".exe") && PathFileExistsW(path) && plain;
    std::wstring result = program ? path : source;
    if (source.ends_with(L"\\Microsoft.Windows.Explorer")) {
        wchar_t windows[MAX_PATH];
        GetWindowsDirectoryW(windows, MAX_PATH);
        result = std::wstring(windows) + L"\\explorer.exe";
    }
    CoTaskMemFree(path);
    CoTaskMemFree(arguments);
    return result;
}

// Windows keeps the pinned apps, in order, as a list of shell item ids.
std::vector<std::wstring> taskbarPins() {
    static const wchar_t key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Taskband";
    std::vector<std::wstring> pins;
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"Favorites", RRF_RT_REG_BINARY, nullptr, nullptr, &size) != ERROR_SUCCESS) return pins;
    std::vector<BYTE> data(size);
    if (RegGetValueW(HKEY_CURRENT_USER, key, L"Favorites", RRF_RT_REG_BINARY, nullptr, data.data(), &size) != ERROR_SUCCESS) return pins;
    for (size_t at = 0; at + 5 < size && data[at] == 0;) {
        DWORD length;
        memcpy(&length, &data[at + 1], 4);
        at += 5;
        if (length > size - at) break;
        auto* ids = (PCIDLIST_ABSOLUTE)&data[at];
        ComPtr<IShellItem> item;
        if (IDListContainerIsConsistent(ids, length) && SUCCEEDED(SHCreateItemFromIDList(ids, IID_PPV_ARGS(&item)))) {
            PWSTR text = nullptr;
            std::wstring pin;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &text))) pin = targetOf(text);
            else if (SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &text)) && wcschr(text, L'!')) pin = std::wstring(L"shell:AppsFolder\\") + text;
            CoTaskMemFree(text);
            if (!pin.empty() && std::ranges::none_of(pins, [&](auto& p) { return !_wcsicmp(p.c_str(), pin.c_str()); })) pins.push_back(pin);
        }
        at += length;
    }
    return pins;
}

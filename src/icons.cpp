#include "icons.h"
#include "ui.h"
#include <cwctype>

using namespace Gdiplus;

namespace {
constexpr DWORD kMark = 0x314E4349;  // "ICN1"
struct Header { DWORD mark; int width, height, nameLength; };

std::wstring fileFor(const std::wstring& item, int size) {
    ULONGLONG hash = 14695981039346656037ull;
    for (wchar_t c : item) hash = (hash ^ towlower(c)) * 1099511628211ull;
    wchar_t name[40];
    swprintf(name, 40, L"\\%016llx-%d.icon", hash, size);
    return dataDirectory() + L"\\icons" + name;
}
}

SavedIcon savedIcon(const std::wstring& item, int size) {
    SavedIcon icon;
    HANDLE file = CreateFileW(fileFor(item, size).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return icon;
    Header h{};
    DWORD read = 0;
    if (ReadFile(file, &h, sizeof(h), &read, nullptr) && read == sizeof(h) && h.mark == kMark && h.nameLength >= 0 && h.nameLength < 1024 && h.width >= 0 && h.width <= 1024 && h.height >= 0 && h.height <= 1024) {
        icon.name.resize(h.nameLength);
        const DWORD nameBytes = h.nameLength * sizeof(wchar_t);
        icon.found = ReadFile(file, icon.name.data(), nameBytes, &read, nullptr) && read == nameBytes;
        if (icon.found && h.width && h.height) {
            auto image = std::make_unique<Bitmap>(h.width, h.height, PixelFormat32bppPARGB);
            BitmapData data;
            Rect all(0, 0, h.width, h.height);
            if (image->LockBits(&all, ImageLockModeWrite, PixelFormat32bppPARGB, &data) == Ok) {
                const DWORD bytes = (DWORD)(data.Stride * h.height);
                icon.found = ReadFile(file, data.Scan0, bytes, &read, nullptr) && read == bytes;
                image->UnlockBits(&data);
            }
            if (icon.found) icon.image = std::move(image);
        }
        // Apps change their icons now and then, so look again once a week.
        FILETIME written, now;
        GetFileTime(file, nullptr, nullptr, &written);
        GetSystemTimeAsFileTime(&now);
        auto ticks = [](FILETIME t) { return (ULONGLONG)t.dwHighDateTime << 32 | t.dwLowDateTime; };
        icon.old = ticks(now) > ticks(written) + 7 * 864000000000ull;
    }
    CloseHandle(file);
    return icon;
}

void requestIcons(const std::vector<std::wstring>& items, int size) {
    std::wstring arguments = L"--icons " + std::to_wstring(size);
    for (const auto& item : items) arguments += L" \"" + item + L"\"";
    if (!items.empty()) launchSelf(arguments);
}

void storeIcon(const std::wstring& item, int size, const std::wstring& name, Bitmap* image) {
    const std::wstring path = fileFor(item, size), draft = path + L".new";
    Header h{kMark, image ? (int)image->GetWidth() : 0, image ? (int)image->GetHeight() : 0, (int)std::min<size_t>(name.size(), 1000)};
    HANDLE file = CreateFileW(draft.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written;
    bool good = WriteFile(file, &h, sizeof(h), &written, nullptr) && WriteFile(file, name.data(), h.nameLength * sizeof(wchar_t), &written, nullptr);
    BitmapData data;
    Rect all(0, 0, h.width, h.height);
    if (good && image && image->LockBits(&all, ImageLockModeRead, PixelFormat32bppPARGB, &data) == Ok) {
        for (int y = 0; y < h.height && good; y++) good = WriteFile(file, (BYTE*)data.Scan0 + (ptrdiff_t)y * data.Stride, h.width * 4, &written, nullptr);
        image->UnlockBits(&data);
    }
    CloseHandle(file);
    // Swapped in whole, so the dock never reads half an icon
    if (!good || !MoveFileExW(draft.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(draft.c_str());
}

int saveIcons(int count, wchar_t** arguments) {
    CreateDirectoryW((dataDirectory() + L"\\icons").c_str(), nullptr);
    const int size = count > 2 ? std::clamp(_wtoi(arguments[2]), 16, 512) : 72;
    for (int i = 3; i < count; i++) storeIcon(arguments[i], size, itemName(arguments[i]), loadIcon(arguments[i], size).get());
    if (HWND shell = FindWindowW(kRuntimeClass, nullptr)) PostMessageW(shell, kWindowsMessage, 0, 0);
    return 0;
}

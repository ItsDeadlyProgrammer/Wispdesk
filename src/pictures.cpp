#include "pictures.h"
#include "catalogue.h"
#include "look.h"
#include "scenes.h"
#include "ui.h"
#include <shobjidl.h>
#include <shlwapi.h>
#include <winhttp.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <memory>
#include <random>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace {
constexpr wchar_t kHost[] = L"upload.wikimedia.org";
constexpr size_t kKeep = 8, kKeepPaintings = 40;
constexpr int kPainter = 3;  // goes up when the scenes change, so old paintings are not used again
constexpr DWORD kLargest = 60 * 1024 * 1024;

struct CloseInternet { void operator()(void* h) const { WinHttpCloseHandle(h); } };
using Internet = std::unique_ptr<void, CloseInternet>;

fs::path pictureFolder() {
    fs::path path = fs::path(dataDirectory()) / L"pictures";
    std::error_code ignored;
    fs::create_directories(path, ignored);
    return path;
}

std::wstring fileName(const Picture& picture) {
    // The hash prefix keeps names unique without needing the (sometimes very long) title.
    std::wstring name;
    unsigned long long hash = 1469598103934665603ull;
    for (const wchar_t* c = picture.path; *c; c++) hash = (hash ^ *c) * 1099511628211ull;
    for (int i = 0; i < 16; i++, hash >>= 4) name += L"0123456789abcdef"[hash & 15];
    return name;
}

const wchar_t kOffline[] = L"Couldn't download the picture. Check your internet connection and try again.";

// Returns an empty string, or what went wrong.
std::wstring download(const Picture& picture, int width, const fs::path& target) {
    const std::wstring path = picture.path;
    const std::wstring size = std::to_wstring(width);
    const std::wstring url = L"/wikipedia/commons/thumb/" + path + L"/" + size + L"px-" + path.substr(path.rfind(L'/') + 1);
    // Wikimedia asks every program to say what it is and where its makers can be reached.
    Internet session(WinHttpOpen(L"Wispdesk/2.0.2 (https://github.com/ItsDeadlyProgrammer/Wispdesk)", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0));
    if (!session) return kOffline;
    WinHttpSetTimeouts(session.get(), 10000, 10000, 15000, 30000);
    Internet connection(WinHttpConnect(session.get(), kHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection) return kOffline;
    const wchar_t* accept[] = {L"image/jpeg", nullptr};
    Internet request(WinHttpOpenRequest(connection.get(), L"GET", url.c_str(), nullptr, nullptr, accept, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_ESCAPE_DISABLE));
    DWORD status = 0, bytes = sizeof(status);
    if (!request || !WinHttpSendRequest(request.get(), nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request.get(), nullptr) ||
        !WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &bytes, nullptr)) return kOffline;
    if (status == 429) return L"Wikimedia Commons is busy. Please try again in a minute.";
    if (status != 200) return L"Wikimedia Commons didn't provide that picture. Please try another one.";

    fs::path partial = target;
    partial += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetCurrentThreadId());
    HANDLE file = CreateFileW(partial.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return L"The picture could not be saved. Check that the disk isn't full.";
    std::vector<BYTE> block(65536);
    DWORD total = 0;
    bool ok = true;
    for (DWORD read = 1; ok && read;) {
        DWORD written = 0;
        ok = WinHttpReadData(request.get(), block.data(), (DWORD)block.size(), &read);
        if (ok && !total) ok = read > 2 && block[0] == 0xFF && block[1] == 0xD8;
        ok = ok && (total += read) <= kLargest && WriteFile(file, block.data(), read, &written, nullptr) && written == read;
    }
    CloseHandle(file);
    ok = ok && MoveFileExW(partial.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);
    if (ok) return L"";
    DeleteFileW(partial.c_str());
    return L"The download was interrupted. Please try again.";
}

// Keeps only the most recent downloads, so shuffling for months does not fill the disk.
void trim(const fs::path& directory, size_t keep = kKeep) {
    std::error_code ignored;
    std::vector<fs::directory_entry> files;
    for (const auto& entry : fs::directory_iterator(directory, ignored)) if (entry.path().extension() == L".jpg") files.push_back(entry);
    if (files.size() <= keep) return;
    std::ranges::sort(files, [&](auto& a, auto& b) { return a.last_write_time(ignored) > b.last_write_time(ignored); });
    for (size_t i = keep; i < files.size(); i++) for (const wchar_t* extra : {L"", L".look", L".mask"}) fs::remove(files[i].path().wstring() + extra, ignored);
}

ComPtr<IDesktopWallpaper> desktop() {
    ComPtr<IDesktopWallpaper> wallpaper;
    CoCreateInstance(__uuidof(DesktopWallpaper), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&wallpaper));
    return wallpaper;
}

SIZE sizeOf(const Screen& s) { return {s.area.right - s.area.left, s.area.bottom - s.area.top}; }

SIZE largestScreen() {
    SIZE size{};
    for (const auto& s : screens()) if (const SIZE own = sizeOf(s); own.cx * own.cy > size.cx * size.cy) size = own;
    return size;
}

SIZE mainScreen() { return sizeOf(screens().front()); }

bool saveJpeg(Gdiplus::Bitmap& image, const std::wstring& path) {
    const CLSID jpeg{0x557CF401, 0x1A04, 0x11D3, {0x9A, 0x73, 0x00, 0x00, 0xF8, 0x1E, 0xF3, 0x2E}};
    ULONG quality = 97;
    Gdiplus::EncoderParameters options{1, {{Gdiplus::EncoderQuality, 1, Gdiplus::EncoderParameterValueTypeLong, &quality}}};
    return image.Save(path.c_str(), &jpeg, &options) == Gdiplus::Ok;
}

// Paints a scene for this moment and works out where the clock goes and what stands in front of it.
std::wstring preparePainting(const Scene& scene, std::wstring& file) {
    const SIZE size = largestScreen(), screen = mainScreen();
    const auto monitors = screens();
    unsigned layout = 2166136261u;
    for (const auto& m : monitors) for (LONG v : {sizeOf(m).cx, sizeOf(m).cy}) layout = (layout ^ (unsigned)v) * 16777619u;
    SYSTEMTIME now;
    GetLocalTime(&now);
    // The light moves in steps of ten minutes. Each painting is kept for the next time it is wanted.
    const int slot = (now.wHour * 60 + now.wMinute) / 10;
    const fs::path directory = pictureFolder() / L"scenes";
    std::error_code ignored;
    fs::create_directories(directory, ignored);
    wchar_t name[120];
    swprintf(name, 120, L"%ls-%03d-%ldx%ld-%08x-%d.jpg", scene.id, slot, size.cx, size.cy, layout, kPainter);
    file = (directory / name).wstring();
    if (fs::exists(file, ignored) && recallLook(file)) {
        fs::last_write_time(file, fs::file_time_type::clock::now(), ignored);
        return L"";
    }
    Painting painting = paintScene(scene, size.cx, size.cy, (slot * 10 + 5) / 60.f);
    Gdiplus::Bitmap image(size.cx, size.cy, size.cx * 4, PixelFormat32bppRGB, painting.pixels.data());
    const std::wstring draft = file + L"." + std::to_wstring(GetCurrentProcessId());
    if (!saveJpeg(image, draft)) return L"The picture could not be saved. Check that the disk isn't full.";
    const Gdiplus::RectF area(scene.clockX, scene.clockY, scene.clockWidth, scene.clockHeight);
    Look look = analyse(image, screen, &area);
    look.clockStyle = scene.clockStyle;
    look.depth = true;
    // Windows crops the picture to fit each monitor, so what stands in front of the clock is worked out for each size.
    std::vector<BYTE> mask;
    std::vector<SIZE> done;
    for (const auto& m : monitors) {
        const SIZE own = sizeOf(m);
        if (std::ranges::any_of(done, [&](SIZE d) { return d.cx == own.cx && d.cy == own.cy; })) continue;
        done.push_back(own);
        const RECT clock = clockArea(look, own);
        const float scale = std::max(own.cx / (float)size.cx, own.cy / (float)size.cy), left = (size.cx - own.cx / scale) / 2, top = (size.cy - own.cy / scale) / 2;
        std::vector<BYTE> part;
        for (LONG y = clock.top; y < clock.bottom; y++) for (LONG x = clock.left; x < clock.right; x++) {
            const int sx = std::clamp((int)(left + x / scale), 0, (int)size.cx - 1), sy = std::clamp((int)(top + y / scale), 0, (int)size.cy - 1);
            part.push_back(painting.foreground[(size_t)sy * size.cx + sx]);
        }
        addMask(mask, clock.right - clock.left, clock.bottom - clock.top, part);
    }
    saveLook(look, mask);
    storeLook(file);
    if (!MoveFileExW(draft.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) return L"The picture could not be saved. Check that the disk isn't full.";
    return L"";
}

std::wstring originalFile() { return dataDirectory() + L"\\original-wallpaper.txt"; }
}

const std::vector<Picture>& catalogue() {
    static const std::vector<Picture> all(std::begin(kCatalogue), std::end(kCatalogue));
    return all;
}

const Picture* findPicture(const std::wstring& id) {
    if (!id.starts_with(kOnlinePrefix)) return nullptr;
    for (const auto& p : catalogue()) if (id.substr(wcslen(kOnlinePrefix)) == p.path) return &p;
    return nullptr;
}

std::wstring picturePage(const Picture& picture) {
    const std::wstring path = picture.path;
    return L"https://commons.wikimedia.org/wiki/File:" + path.substr(path.rfind(L'/') + 1);
}

bool isPictureFile(const std::wstring& path) {
    std::wstring extension = PathFindExtensionW(path.c_str());
    std::ranges::transform(extension, extension.begin(), [](wchar_t c) { return (wchar_t)towlower(c); });
    for (auto e : {L".jpg", L".jpeg", L".png", L".bmp", L".tif", L".tiff", L".webp", L".heic", L".avif", L".jxr"}) if (extension == e) return true;
    return false;
}

int previewResource(const Picture& picture) { return 1000 + (int)(&picture - catalogue().data()); }

std::wstring usePicture(const std::wstring& id) {
    std::wstring file = id;
    const Scene* scene = findScene(id);
    if (scene) {
        if (auto problem = preparePainting(*scene, file); !problem.empty()) return problem;
    } else if (id.starts_with(kOnlinePrefix)) {
        const Picture* picture = findPicture(id);
        if (!picture) return L"That picture is no longer in the collection.";
        // Matching the screen keeps Explorer's own copy small. 1920 and 3840 are sizes Wikimedia serves directly.
        const int width = largestScreen().cx > 1920 ? 3840 : 1920;
        const fs::path directory = pictureFolder(), target = directory / (fileName(*picture) + L"-" + std::to_wstring(width) + L".jpg");
        if (!fs::exists(target)) if (auto problem = download(*picture, width, target); !problem.empty()) return problem;
        std::error_code ignored;
        fs::last_write_time(target, fs::file_time_type::clock::now(), ignored);
        trim(directory);
        file = target.wstring();
    }
    if (!fs::exists(file)) return L"That file is missing.";
    auto wallpaper = desktop();
    if (!wallpaper) return L"Windows did not allow the wallpaper to be changed.";
    if (!fs::exists(originalFile())) {
        PWSTR before = nullptr;
        DESKTOP_WALLPAPER_POSITION position = DWPOS_FILL;
        wallpaper->GetPosition(&position);
        if (SUCCEEDED(wallpaper->GetWallpaper(nullptr, &before)) && before) {
            const std::wstring text = std::to_wstring(position) + before;
            if (HANDLE out = CreateFileW(originalFile().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr); out != INVALID_HANDLE_VALUE) {
                DWORD written;
                WriteFile(out, text.data(), (DWORD)(text.size() * sizeof(wchar_t)), &written, nullptr);
                CloseHandle(out);
            }
        }
        CoTaskMemFree(before);
    }
    // Explorer shows the picture and cross-fades to it, so nothing here has to stay in memory.
    PWSTR showing = nullptr;
    const bool same = SUCCEEDED(wallpaper->GetWallpaper(nullptr, &showing)) && showing && !_wcsicmp(showing, file.c_str());
    CoTaskMemFree(showing);
    DESKTOP_WALLPAPER_POSITION position = DWPOS_CENTER;
    wallpaper->GetPosition(&position);
    if (position != DWPOS_FILL) wallpaper->SetPosition(DWPOS_FILL);
    if (!same && FAILED(wallpaper->SetWallpaper(nullptr, file.c_str()))) return L"Windows could not open that picture.";
    if (!scene) {
        Gdiplus::Bitmap image(file.c_str());
        saveLook(image.GetLastStatus() == Gdiplus::Ok ? analyse(image, mainScreen(), nullptr) : Look{}, {});
    }
    Config::savePicture(id);
    // The clock and colours change now, together with the picture; tidying up can wait.
    if (HWND shell = FindWindowW(kRuntimeClass, nullptr)) PostMessageW(shell, kReloadMessage, 0, 0);
    if (scene) trim(pictureFolder() / L"scenes", kKeepPaintings);
    return L"";
}

std::wstring useNextPicture() {
    Config config;
    config.load();
    std::vector<std::wstring> choices;
    if (config.genre == L"My pictures") choices = config.library;
    else if (config.genre.empty() || config.genre == L"Scenes") for (const auto& scene : scenes()) choices.push_back(std::wstring(L"scene:") + scene.id);
    else for (const auto& p : catalogue()) if (config.genre == L"All photos" || config.genre == p.genre) choices.push_back(std::wstring(kOnlinePrefix) + p.path);
    std::erase(choices, config.picture);
    if (choices.empty()) return L"There are no other pictures in this genre.";
    std::mt19937 random(std::random_device{}());
    return usePicture(choices[random() % choices.size()]);
}

void restoreOriginalPicture() {
    HANDLE in = CreateFileW(originalFile().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) return;
    std::wstring path(MAX_PATH * 4, L'\0');
    DWORD bytes = 0;
    ReadFile(in, path.data(), (DWORD)(path.size() * sizeof(wchar_t)), &bytes, nullptr);
    CloseHandle(in);
    path.resize(bytes / sizeof(wchar_t));
    if (path.empty()) return;
    auto wallpaper = desktop();
    if (!wallpaper) return;
    wallpaper->SetPosition((DESKTOP_WALLPAPER_POSITION)std::clamp(path[0] - L'0', 0, 5));
    if (FAILED(wallpaper->SetWallpaper(nullptr, path.c_str() + 1))) return;
    DeleteFileW(originalFile().c_str());
    // From here on it is an ordinary picture, so no scene comes back and the clock and colours match it.
    Gdiplus::Bitmap image(path.c_str() + 1);
    const bool readable = image.GetLastStatus() == Gdiplus::Ok;
    saveLook(readable ? analyse(image, mainScreen(), nullptr) : Look{}, {});
    Config config;
    config.load();
    config.picture = readable ? path.substr(1) : L"none";
    config.shuffleMinutes = 0;
    config.save();
}
